// ============================================================================
// editing.cpp —— 编辑会话、剪贴板与撤销历史
// 所属：src/app（osm_workbench 可执行目标）
//
// 作用：实现 AppController 一侧的编辑入口：准备完整编辑数据、应用一次编辑、
//      撤销/重做、复制/剪切/粘贴/删除，以及它们共用的后台任务。
// 思路：所有「改数据」的动作都走同一个后台任务（读当前快照 → 产新快照 →
//      重建地图），因此撤销与普通编辑在界面上完全同构：一样会更新统计、
//      让旧检测结果失效、在失败时保留原数据。历史只存 applyEdit 产出的补丁
//      （被改动要素的前后状态），栈深上限 64 步，避免逐份复制整份数据。
// 调用：MainWindow 的编辑动作与画布右键菜单；测试经 submitEdit/undoEdit 驱动。
// ============================================================================

#include "appcontroller.h"
#include "io/datacache.h"
#include <QMetaObject>
#include <QThread>
#include <exception>

std::shared_ptr<const osm::OsmData> AppController::editableData() const
{
    const int index = layerIndex(m_activeLayerId);
    return index < 0 ? nullptr : m_fileLayers[index].editedData;
}
bool AppController::hasUnsavedEdits(const QString &id) const
{
    for (const auto &layer : m_fileLayers)
        if ((id.isEmpty() || layer.id == id) && layer.unsaved) return true;
    return false;
}
bool AppController::beginEditing()
{
    if (busy() || !hasStats()) return false;
    if (editableData()) { m_editing = true; emit editingChanged(); return true; }
    startEditTask(EditTask::Prepare); return true;
}
void AppController::stopEditing()
{
    if (!m_editing) return;
    m_editing = false;
    // 历史以「编辑会话」为范围：停止编辑后可编辑数据仍留在工作区，但撤销栈
    // 不再对用户可见，留着它只会在下次误撤销到别的会话的动作。
    clearEditHistory();
    emit editingChanged();
}
void AppController::submitEdit(const app::EditRequest &request)
{
    if (busy() || !m_editing || !editableData()) {
        emit editFailed(tr("请先开始编辑当前文件，并等待当前任务完成。")); return;
    }
    startEditTask(EditTask::Apply, request);
}

// ---------------------------------------------------------------- 剪贴板

bool AppController::copyFeature(int type, qint64 id)
{
    const auto data = editableData();
    if (!m_editing || !data) {
        emit editFailed(tr("请先开始编辑当前文件，再复制要素。")); return false;
    }
    app::EditClipboard clipboard;
    clipboard.type = type;
    clipboard.sourceId = id;
    if (type == 0) {
        const auto node = data->nodes.constFind(id);
        if (node == data->nodes.cend()) { emit editFailed(tr("找不到要复制的节点 %1。").arg(id)); return false; }
        clipboard.coordinates.append(QPointF(node->lon, node->lat));
        clipboard.tags = node->tags;
    } else if (type == 1) {
        const auto way = data->ways.constFind(id);
        if (way == data->ways.cend()) { emit editFailed(tr("找不到要复制的路径 %1。").arg(id)); return false; }
        for (qint64 ref : way->nodeIds) {
            const auto node = data->nodes.constFind(ref);
            if (node != data->nodes.cend()) clipboard.coordinates.append(QPointF(node->lon, node->lat));
        }
        if (clipboard.coordinates.size() < 2) {
            emit editFailed(tr("路径 %1 引用的节点不完整，无法复制。").arg(id)); return false;
        }
        clipboard.tags = way->tags;
        // 只有显式 area=yes 才沿用「面」的粘贴方式；闭合的环岛/环线是闭合道路，
        // 不能因为首尾同点就给它补上 area=yes。
        clipboard.area = app::areaWay(*way);
    } else {
        emit editFailed(tr("关系暂不支持复制粘贴：成员语义无法靠坐标重建，请复制节点或路径。"));
        return false;
    }
    clipboard.valid = true;
    m_editClipboard = clipboard;
    m_pasteCount = 0;
    emit editClipboardChanged();
    return true;
}
bool AppController::cutFeature(int type, qint64 id)
{
    if (!copyFeature(type, id)) return false;
    removeFeature(type, id);
    return true;
}
bool AppController::pasteFeature(bool hasAnchor, double lon, double lat)
{
    if (busy() || !m_editing || !editableData()) {
        emit editFailed(tr("请先开始编辑当前文件，并等待当前任务完成。")); return false;
    }
    if (!m_editClipboard.valid) {
        emit editFailed(tr("剪贴板里还没有要素：先选中要素复制（Ctrl+C），再到地图上粘贴。")); return false;
    }
    submitEdit(app::pasteRequest(m_editClipboard, hasAnchor, lon, lat, ++m_pasteCount));
    return true;
}
void AppController::removeFeature(int type, qint64 id)
{
    app::EditRequest request;
    request.type = type;
    request.id = id;
    request.remove = true;
    submitEdit(request);
}

// ---------------------------------------------------------------- 历史

void AppController::clearEditHistory()
{
    if (m_undoSteps.isEmpty() && m_redoSteps.isEmpty()) return;
    m_undoSteps.clear();
    m_redoSteps.clear();
    emit editHistoryChanged();
}
void AppController::pushEditStep(const std::shared_ptr<const app::EditPatch> &patch, const QString &label)
{
    if (!patch || patch->empty()) return; // 没有实际改动就不占历史
    m_undoSteps.append({patch, label});
    while (m_undoSteps.size() > kMaxEditHistory) m_undoSteps.removeFirst();
    m_redoSteps.clear();
    emit editHistoryChanged();
}
void AppController::undoEdit()
{
    if (busy() || !m_editing || !editableData()) return;
    if (m_undoSteps.isEmpty()) { emit editFailed(tr("没有可撤销的编辑。")); return; }
    startEditTask(EditTask::Undo);
}
void AppController::redoEdit()
{
    if (busy() || !m_editing || !editableData()) return;
    if (m_redoSteps.isEmpty()) { emit editFailed(tr("没有可重做的编辑。")); return; }
    startEditTask(EditTask::Redo);
}

// ---------------------------------------------------------------- 后台任务

void AppController::finishEditThread()
{
    if (!m_editThread) return;
    m_editThread->wait(); m_editThread->deleteLater(); m_editThread = nullptr;
    m_editCancel.reset();
}
void AppController::startEditTask(EditTask task, const app::EditRequest &request)
{
    const bool prepare = task == EditTask::Prepare;
    const bool replay = task == EditTask::Undo || task == EditTask::Redo;
    // 补丁在起线程前就固定下来：busy 会把再次编辑/撤销挡在门外，主线程不会在
    // 线程运行期间改动这两个栈；完成时再出栈，失败时历史保持原样。
    std::shared_ptr<const app::EditPatch> replayPatch;
    QString replayLabel;
    if (replay) {
        const auto &steps = task == EditTask::Undo ? m_undoSteps : m_redoSteps;
        if (steps.isEmpty()) { emit editFailed(tr("没有可撤销或重做的编辑。")); return; }
        replayPatch = steps.last().patch;
        replayLabel = steps.last().label;
    }
    m_busy = true; m_progress = 0;
    setTaskPhase(prepare ? tr("准备完整编辑数据")
                         : task == EditTask::Undo ? tr("撤销编辑并更新地图")
                         : task == EditTask::Redo ? tr("重做编辑并更新地图")
                                                  : tr("应用编辑并更新地图"));
    emit busyChanged(); emit progressChanged();
    const auto path = m_filePath, layerId = m_activeLayerId;
    const auto base = editableData();
    auto cancel = std::make_shared<std::atomic_bool>(false); m_editCancel = cancel;
    m_editThread = QThread::create([this, task, request, path, layerId, base, cancel, replayPatch, replayLabel] {
        std::shared_ptr<const osm::OsmData> result;
        std::shared_ptr<const app::MapScene> scene;
        std::shared_ptr<const app::EditPatch> stepPatch;
        QString error, label = replayLabel;
        qint64 id = 0; int selectedIndex = -1;
        const auto progress = [this](int value) {
            QMetaObject::invokeMethod(this, [this, value] { onProgress(value); }, Qt::QueuedConnection);
        };
        try {
            if (task == EditTask::Prepare) {
                result = osm::io::loadAnalysisData(path, &error,
                    [&](double p) { progress(int(p * 95)); }, cancel.get());
            } else if (task == EditTask::Apply) {
                auto applied = app::applyEdit(*base, request);
                error = applied.error; result = std::move(applied.data); id = applied.id;
                stepPatch = std::move(applied.patch); label = applied.label;
                if (result && !cancel->load()) {
                    progress(20);
                    scene = app::buildMapScene(*result, cancel.get(), [&](double p) { progress(20 + int(p * 79)); });
                    if (!scene) error = tr("地图准备未完成，编辑未应用。");
                    else if (request.type==0) selectedIndex=int(scene->pointIds.indexOf(id));
                    else for (int i=0;i<scene->features.size();++i)
                        if(scene->features[i].layer==request.type&&scene->features[i].id==id){selectedIndex=i;break;}
                }
            } else if (replayPatch) {
                auto replayed = app::applyPatch(*base, *replayPatch, task == EditTask::Redo);
                error = replayed.error; result = std::move(replayed.data); label = replayed.label;
                if (result && !cancel->load()) {
                    progress(20);
                    scene = app::buildMapScene(*result, cancel.get(), [&](double p) { progress(20 + int(p * 79)); });
                    if (!scene) error = tr("地图准备未完成，%1未生效。").arg(task == EditTask::Undo ? tr("撤销") : tr("重做"));
                }
            }
        } catch (const std::exception &e) { error = tr("编辑失败：%1").arg(QString::fromUtf8(e.what())); }
        if (cancel->load()) error = tr("编辑任务已取消，原有数据未改变。");
        if (!result && error.isEmpty()) error = tr("无法准备编辑数据。");
        QMetaObject::invokeMethod(this, [this, task, request, layerId, result, scene, error, id, cancel, selectedIndex, stepPatch, label] {
            finishEditThread();
            const int index = layerIndex(layerId);
            m_busy = false;
            if (!error.isEmpty() || index < 0 || cancel->load()) {
                emit busyChanged(); emit editFailed(cancel->load()?tr("编辑任务已取消，原有数据未改变。"):error); return;
            }
            auto &layer = m_fileLayers[index];
            layer.editedData = result;
            m_editing = true;
            const bool prepare = task == EditTask::Prepare;
            if (!prepare) {
                layer.modified = layer.unsaved = true;
                resetTopology(); resetAttributes();
                m_mapScene = scene;
                auto summary = std::make_shared<osm::OsmData>();
                summary->summaryOnly = true; summary->summaryNodeCount = result->nodes.size();
                summary->summaryWayCount = result->ways.size(); summary->summaryRelationCount = result->relations.size();
                summary->summaryTagKeyCounts = scene->tagKeyCounts; summary->bounds = scene->bounds;
                summary->nodeExtent = result->nodeExtent; summary->sourceFile = result->sourceFile;
                m_data = summary; refreshStatistics(); saveActiveLayer();
                // The disk cache remains an immutable source snapshot; checks and
                // exports explicitly receive this layer's edited snapshot instead.
                emit layersChanged(); emit statsChanged(); emit boundsChanged();
                if (task == EditTask::Apply) pushEditStep(stepPatch, label);
                else if (task == EditTask::Undo) {
                    if (!m_undoSteps.isEmpty()) m_redoSteps.append(m_undoSteps.takeLast());
                    emit editHistoryChanged();
                } else {
                    if (!m_redoSteps.isEmpty()) m_undoSteps.append(m_redoSteps.takeLast());
                    emit editHistoryChanged();
                }
            } else {
                // 换了完整数据（第一次进入编辑或重新准备），旧补丁对不上新快照
                clearEditHistory();
            }
            m_progress = 100; emit progressChanged(); emit busyChanged(); emit editingChanged();
            if (task == EditTask::Apply) {
                emit editApplied(request.type, id);
                if (selectedIndex>=0) emit editedFeatureReady(app::MapSelection{layerId,scene,request.type,selectedIndex});
            } else if (!prepare) {
                emit editReverted(label, task == EditTask::Undo);
            }
        }, Qt::QueuedConnection);
    });
    m_editThread->start();
}
