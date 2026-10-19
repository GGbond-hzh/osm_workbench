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
    startEditTask(true); return true;
}
void AppController::stopEditing()
{
    if (!m_editing) return;
    m_editing = false; emit editingChanged();
}
void AppController::submitEdit(const app::EditRequest &request)
{
    if (busy() || !m_editing || !editableData()) {
        emit editFailed(tr("请先开始编辑当前文件，并等待当前任务完成。")); return;
    }
    startEditTask(false, request);
}
void AppController::finishEditThread()
{
    if (!m_editThread) return;
    m_editThread->wait(); m_editThread->deleteLater(); m_editThread = nullptr;
    m_editCancel.reset();
}
void AppController::startEditTask(bool prepare, const app::EditRequest &request)
{
    m_busy = true; m_progress = 0;
    setTaskPhase(prepare ? tr("准备完整编辑数据") : tr("应用编辑并更新地图"));
    emit busyChanged(); emit progressChanged();
    const auto path = m_filePath, layerId = m_activeLayerId;
    const auto base = editableData();
    auto cancel = std::make_shared<std::atomic_bool>(false); m_editCancel = cancel;
    m_editThread = QThread::create([this, prepare, request, path, layerId, base, cancel] {
        std::shared_ptr<const osm::OsmData> result;
        std::shared_ptr<const app::MapScene> scene;
        QString error; qint64 id = 0; int selectedIndex = -1;
        const auto progress = [this](int value) {
            QMetaObject::invokeMethod(this, [this, value] { onProgress(value); }, Qt::QueuedConnection);
        };
        try {
            if (prepare) {
                result = osm::io::loadAnalysisData(path, &error,
                    [&](double p) { progress(int(p * 95)); }, cancel.get());
            } else {
                auto applied = app::applyEdit(*base, request);
                error = applied.error; result = std::move(applied.data); id = applied.id;
                if (result && !cancel->load()) {
                    progress(20);
                    scene = app::buildMapScene(*result, cancel.get(), [&](double p) { progress(20 + int(p * 79)); });
                    if (!scene) error = tr("地图准备未完成，编辑未应用。");
                    else if (request.type==0) selectedIndex=int(scene->pointIds.indexOf(id));
                    else for (int i=0;i<scene->features.size();++i)
                        if(scene->features[i].layer==request.type&&scene->features[i].id==id){selectedIndex=i;break;}
                }
            }
        } catch (const std::exception &e) { error = tr("编辑失败：%1").arg(QString::fromUtf8(e.what())); }
        if (cancel->load()) error = tr("编辑任务已取消，原有数据未改变。");
        if (!result && error.isEmpty()) error = tr("无法准备编辑数据。");
        QMetaObject::invokeMethod(this, [this, prepare, request, layerId, result, scene, error, id, cancel, selectedIndex] {
            finishEditThread();
            const int index = layerIndex(layerId);
            m_busy = false;
            if (!error.isEmpty() || index < 0 || cancel->load()) {
                emit busyChanged(); emit editFailed(cancel->load()?tr("编辑任务已取消，原有数据未改变。"):error); return;
            }
            auto &layer = m_fileLayers[index];
            layer.editedData = result;
            m_editing = true;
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
            }
            m_progress = 100; emit progressChanged(); emit busyChanged(); emit editingChanged();
            if (!prepare) {
                emit editApplied(request.type, id);
                if (selectedIndex>=0) emit editedFeatureReady(app::MapSelection{layerId,scene,request.type,selectedIndex});
            }
        }, Qt::QueuedConnection);
    });
    m_editThread->start();
}
