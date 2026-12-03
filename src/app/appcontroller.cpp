// ============================================================================
// appcontroller.cpp —— 控制器实现：线程调度、状态拼装与线程回收
// 所属：src/app（osm_workbench 可执行目标）
//
// 作用：parse()/exportTo() 创建 worker + QThread 并接线信号；onParseFinished
//       把统计同时写入结构化字段（计数/耗时/内存/范围）与概览文本，并填充
//       标签 Top20 模型；setFilePath/clearFile 会先失效旧统计；
//       finishThread()/finishExportThread() 回收线程。
// 思路：worker 一律经 finished/failed → deleteLater() 在所属线程销毁，
//       QThread 用 quit()+wait() 回收，避免跨线程销毁 QObject；
//       cancel() 直接置 worker 的原子标志（工作线程运行期事件循环未启动，
//       不能依赖跨线程队列信号）。
// 调用：MainWindow 持有本对象；信号驱动状态栏、停靠面板与事件日志刷新。
// ============================================================================

#include "appcontroller.h"

#include "exportworker.h"
#include "layerexportworker.h"
#include "data/geometry/CoordinateTransform.h"
#include "data/geometry/CrsCatalog.h"
#include "data/osm/osmdata.h"
#include "parseworker.h"
#include "algo/stats/osmstats.h"
#include "tagcountmodel.h"
#include "topologyworker.h"
#include "cleanworker.h"
#include "attributeworker.h"
#include "allchecksworker.h"
#include "io/datacache.h"

#include <QFileInfo>
#include <exception>
#include <QThread>
#include <QTimer>

AppController::AppController(QObject *parent)
    : QObject(parent)
    , m_statsText(tr("尚未解析数据"))
    , m_tagModel(new TagCountModel(this))
{
    // 重投影结果（含完整场景与目标坐标数据）经队列信号回到 GUI 线程，
    // 跨线程传参要求类型先注册
    qRegisterMetaType<app::ReprojectResult>("app::ReprojectResult");
}

AppController::~AppController()
{
    m_navigationCancel.store(true);
    if (m_navigationThread) m_navigationThread->wait();
    if (m_editCancel) m_editCancel->store(true);
    finishEditThread();
    if (m_allChecksWorker) m_allChecksWorker->cancel();
    finishAllChecksThread();
    if (m_cleanWorker) m_cleanWorker->cancel();
    finishCleanThread();
    osm::io::discardParsedData();
    if (m_attributeWorker) m_attributeWorker->cancel();
    finishAttributesThread();
    finishThread();
    finishExportThread();
    if (m_reprojectWorker) m_reprojectWorker->cancel();
    finishReprojectThread();
    if (m_layerExportWorker) m_layerExportWorker->cancel();
    finishLayerExportThread();
    finishTopologyThread();
}

void AppController::resetTopology()
{
    m_qualityReport = {};
    m_topologyReport.reset();
    m_topologyText.clear();
    m_topologyElapsedMs = 0.0;
    m_topologyPeakMemoryBytes = -1;
}

void AppController::resetClean()
{
    // 清洗统计描述的是「刚才那一次对当前文件做了什么」，文件一变就没有意义了
    m_cleanReport.reset();
    m_cleanText.clear();
    m_cleanElapsedMs = 0.0;
    m_cleanPeakMemoryBytes = -1;
}

void AppController::resetStats()
{
    m_mapScene.reset();
    // 拓扑报告描述的是「当前文件」，统计数据被清空意味着当前文件变了或没了，
    // 报告必须一起失效
    resetTopology();
    resetClean();
    resetAttributes();
    m_data.reset();
    m_hasStats = false;
    m_nodeCount = 0;
    m_wayCount = 0;
    m_relationCount = 0;
    m_elapsedMs = 0.0;
    m_peakMemoryBytes = -1;
    m_bounds = osm::Bounds{};
    m_statsText = tr("尚未解析数据");
    m_tagModel->setRows({});
}

QString AppController::sourceFileName() const
{
    return m_filePath.isEmpty() ? QString() : QFileInfo(m_filePath).fileName();
}

QString AppController::sourceFormat() const
{
    const QString suffix = QFileInfo(m_filePath).suffix().toLower();
    if (suffix == QLatin1String("pbf"))
        return tr("OSM PBF（二进制）");
    if (suffix == QLatin1String("osmx"))
        return tr("OSMX（本工程二进制中间格式）");
    if (suffix == QLatin1String("osm") || suffix == QLatin1String("xml"))
        return tr("OSM XML");
    return suffix.isEmpty() ? tr("未知") : suffix.toUpper();
}

void AppController::setFileUrl(const QUrl &url)
{
    const QString localPath = url.isLocalFile() ? url.toLocalFile() : url.toString();
    setFilePath(localPath);
}

QAbstractItemModel *AppController::tagModel() const
{
    return m_tagModel;
}

void AppController::parse()
{
    if (m_busy)
        return;
    const int editIndex = layerIndex(m_activeLayerId);
    if (editIndex >= 0 && m_fileLayers[editIndex].modified) {
        emit parseFailed(tr("该图层含工作区编辑；重新解析会丢失这些修改。请先导出，再移除图层并打开源文件。")); return;
    }
    stopEditing();
    if (m_filePath.isEmpty() || !QFileInfo::exists(m_filePath)) {
        onParseFailed(tr("请先选择有效的 OSM 文件"));
        return;
    }

    setTaskPhase(tr("读取源文件"));
    m_busy = true;
    emit busyChanged();
    m_progress = 0;
    emit progressChanged();

    m_worker = new ParseWorker;
    m_worker->setSourceFile(m_filePath);
    m_thread = new QThread(this);
    m_worker->moveToThread(m_thread);
    connect(m_thread, &QThread::started, m_worker, &ParseWorker::run);
    connect(m_worker, &ParseWorker::phaseChanged, this, &AppController::setTaskPhase);
    connect(m_worker, &ParseWorker::progressChanged, this, &AppController::onProgress);
    connect(m_worker, &ParseWorker::finished, this, &AppController::onParseFinished);
    connect(m_worker, &ParseWorker::failed, this, &AppController::onParseFailed);
    // 工作对象必须在其所属线程中销毁。原来的 finishThread() 从 GUI 线程
    // delete m_worker，会导致跨线程 QObject 销毁，下一次解析可能失效。
    connect(m_worker, &ParseWorker::finished, m_worker, &QObject::deleteLater);
    connect(m_worker, &ParseWorker::failed, m_worker, &QObject::deleteLater);
    connect(m_worker, &ParseWorker::finished, m_thread, &QThread::quit);
    connect(m_worker, &ParseWorker::failed, m_thread, &QThread::quit);
    m_thread->start();
}

void AppController::cancel()
{
    m_navigationCancel.store(true);
    if (m_editCancel) m_editCancel->store(true);
    m_pendingFiles.clear();
    // run() 执行期间工作线程的事件循环尚未运行，QueuedConnection 永远
    // 无法及时执行。cancel() 只写原子标志，跨线程直接调用是安全的。
    if (m_worker)
        m_worker->cancel();
    if (m_exportWorker)
        m_exportWorker->cancel();
    if (m_reprojectWorker)
        m_reprojectWorker->cancel();
    if (m_layerExportWorker)
        m_layerExportWorker->cancel();
    if (m_topologyWorker)
        m_topologyWorker->cancel();
    if (m_cleanWorker)
        m_cleanWorker->cancel();
    if (m_attributeWorker)
        m_attributeWorker->cancel();
    if (m_allChecksWorker)
        m_allChecksWorker->cancel();
}

void AppController::runTopology()
{
    if (m_busy)
        return;
    if (m_filePath.isEmpty() || !QFileInfo::exists(m_filePath)) {
        emit topologyFailed(tr("请先选择有效的 OSM 文件"));
        return;
    }

    setTaskPhase(tr("拓扑检查准备"));
    m_busy = true;
    emit busyChanged();
    m_progress = 0;
    emit progressChanged();

    m_topologyWorker = new TopologyWorker;
    m_topologyWorker->setSourceFile(m_filePath);
    m_topologyWorker->setData(editableData());
    m_topologyThread = new QThread(this);
    m_topologyWorker->moveToThread(m_topologyThread);
    connect(m_topologyThread, &QThread::started, m_topologyWorker, &TopologyWorker::run);
    connect(m_topologyWorker, &TopologyWorker::phaseChanged, this, &AppController::setTaskPhase);
    connect(m_topologyWorker, &TopologyWorker::progressChanged, this,
            &AppController::onTopologyProgress);
    connect(m_topologyWorker, &TopologyWorker::finished, this,
            &AppController::onTopologyFinished);
    connect(m_topologyWorker, &TopologyWorker::failed, this, &AppController::onTopologyFailed);
    // 生命周期与 parse() 一致：worker 在其所属线程里释放，线程用 quit()+wait() 回收
    connect(m_topologyWorker, &TopologyWorker::finished, m_topologyWorker,
            &QObject::deleteLater);
    connect(m_topologyWorker, &TopologyWorker::failed, m_topologyWorker, &QObject::deleteLater);
    connect(m_topologyWorker, &TopologyWorker::finished, m_topologyThread, &QThread::quit);
    connect(m_topologyWorker, &TopologyWorker::failed, m_topologyThread, &QThread::quit);
    m_topologyThread->start();
}

void AppController::onTopologyProgress(int percent)
{
    m_progress = percent;
    emit progressChanged();
}

void AppController::onTopologyFinished(std::shared_ptr<osm::qa::TopologyReport> report,
                                       double elapsedMs, qint64 peakMemoryBytes)
{
    finishTopologyThread();

    m_topologyReport = std::move(report);
    m_topologyElapsedMs = elapsedMs;
    m_topologyPeakMemoryBytes = peakMemoryBytes;
    updateTopologyText();
    captureIssueBaseline();

    m_busy = false;
    emit busyChanged();
    m_progress = 100;
    emit progressChanged();
    saveActiveLayer();
    emit topologyFinished();
}

void AppController::onTopologyFailed(const QString &message)
{
    finishTopologyThread();

    m_busy = false;
    emit busyChanged();
    emit topologyFailed(message);
}

void AppController::finishTopologyThread()
{
    if (m_topologyThread && m_topologyThread->isRunning()) {
        m_topologyThread->quit();
        m_topologyThread->wait();
    }
    // worker 已通过 finished/failed -> deleteLater() 在工作线程中释放
    m_topologyWorker = nullptr;
    if (m_topologyThread) {
        m_topologyThread->deleteLater();
        m_topologyThread = nullptr;
    }
}

void AppController::runAutoClean()
{
    if (busy())
        return;
    if (!hasStats() || m_filePath.isEmpty()) {
        emit autoCleanFailed(tr("请先选中并解析一个文件图层，再执行自动清洗。"));
        return;
    }
    captureIssueBaseline();

    setTaskPhase(tr("自动清洗准备"));
    m_busy = true;
    emit busyChanged();
    m_progress = 0;
    emit progressChanged();

    m_cleanWorker = new CleanWorker;
    m_cleanWorker->setSourceFile(m_filePath);
    // 已有编辑/上一轮清洗的结果时，从那份工作区数据继续洗：重新解析源文件会
    // 把用户此前在编辑器里做的修改全部丢掉
    m_cleanWorker->setData(editableData());
    auto qualityOptions = this->qualityOptions();
    const auto qualityBefore = qualityBaseline();
    if (qualityBefore.ok()) qualityOptions.evaluatedAt = qualityBefore.evaluatedAt;
    m_cleanWorker->setQualityOptions(qualityOptions);
    m_cleanThread = new QThread(this);
    m_cleanWorker->moveToThread(m_cleanThread);
    connect(m_cleanThread, &QThread::started, m_cleanWorker, &CleanWorker::run);
    connect(m_cleanWorker, &CleanWorker::phaseChanged, this, &AppController::setTaskPhase);
    connect(m_cleanWorker, &CleanWorker::progressChanged, this, &AppController::onCleanProgress);
    connect(m_cleanWorker, &CleanWorker::finished, this, &AppController::onCleanFinished);
    connect(m_cleanWorker, &CleanWorker::failed, this, &AppController::onCleanFailed);
    // 生命周期与 parse()/runTopology() 一致：worker 在所属线程里释放
    connect(m_cleanWorker, &CleanWorker::finished, m_cleanWorker, &QObject::deleteLater);
    connect(m_cleanWorker, &CleanWorker::failed, m_cleanWorker, &QObject::deleteLater);
    connect(m_cleanWorker, &CleanWorker::finished, m_cleanThread, &QThread::quit);
    connect(m_cleanWorker, &CleanWorker::failed, m_cleanThread, &QThread::quit);
    m_cleanThread->start();
}

void AppController::onCleanProgress(int percent)
{
    m_progress = percent;
    emit progressChanged();
}

void AppController::onCleanFinished(std::shared_ptr<osm::OsmData> data,
                                    std::shared_ptr<const app::MapScene> scene,
                                    std::shared_ptr<osm::qa::TopologyReport> remaining,
                                    std::shared_ptr<osm::qa::AttributeReport> remainingAttributes,
                                    std::shared_ptr<osm::cleaner::CleanReport> report,
                                    double recheckMs, double elapsedMs,
                                    qint64 peakMemoryBytes,
                                    std::shared_ptr<osm::qa::QualityComparison> quality)
{
    finishCleanThread();

    const int index = layerIndex(m_activeLayerId);
    if (!data || !scene || index < 0) {
        m_busy = false;
        emit busyChanged();
        emit autoCleanFailed(tr("清洗结果无法应用到当前文件图层。"));
        return;
    }

    auto &layer = m_fileLayers[index];
    m_qualityReport = quality ? quality->after : osm::qa::QualityReport{};
    if (quality && !layer.qualityBaseline.ok()) layer.qualityBaseline = quality->before;
    // 与编辑同样的落地方式：清洗结果只写进工作区快照，源文件不动；导出的
    // 「勾选文件」拿的正是 editedData，所以用户导出即得到清洗后的数据
    layer.editedData = data;
    layer.modified = layer.unsaved = true;
    // 清洗整份替换了可编辑数据，旧编辑补丁对不上新快照
    clearEditHistory();

    m_cleanReport = std::move(report);
    m_cleanElapsedMs = elapsedMs;
    m_cleanPeakMemoryBytes = peakMemoryBytes;

    m_mapScene = std::move(scene);
    // 属性复检与拓扑复检同时完成，仪表盘拿到的是一份完整当前快照。
    m_attributeReport = std::move(remainingAttributes);
    m_attributesElapsedMs = recheckMs;
    m_allChecksElapsedMs = 0.0;
    // 复检结果成为「当前文件的拓扑报告」：面板与画布标注显示的是清洗之后还剩
    // 多少问题，而不是清洗之前有多少
    m_topologyReport = std::move(remaining);
    // 面板上的「检查耗时」显示的是这次复检自己的耗时，不是整条清洗流水线的
    // 耗时（后者在清洗摘要里单独给出）
    m_topologyElapsedMs = recheckMs;
    m_topologyPeakMemoryBytes = peakMemoryBytes;
    updateTopologyText();
    updateCleanText();

    // 与编辑一致：统计与图层持有的是「汇总模型」，完整要素留在 editedData 里，
    // 避免同一份数据在界面层被复制两遍
    auto summary = std::make_shared<osm::OsmData>();
    summary->summaryOnly = true;
    summary->summaryNodeCount = data->nodes.size();
    summary->summaryWayCount = data->ways.size();
    summary->summaryRelationCount = data->relations.size();
    summary->summaryTagKeyCounts = m_mapScene->tagKeyCounts;
    summary->bounds = m_mapScene->bounds;
    summary->nodeExtent = data->nodeExtent;
    summary->sourceFile = data->sourceFile;
    m_data = std::move(summary);
    refreshStatistics();
    saveActiveLayer();

    m_busy = false;
    m_progress = 100;
    emit busyChanged();
    emit progressChanged();
    emit statsChanged();
    emit boundsChanged();
    emit layersChanged();
    emit autoCleanFinished();
}

void AppController::onCleanFailed(const QString &message)
{
    finishCleanThread();
    m_busy = false;
    emit busyChanged();
    emit autoCleanFailed(message);
}

void AppController::finishCleanThread()
{
    if (m_cleanThread && m_cleanThread->isRunning()) {
        m_cleanThread->quit();
        m_cleanThread->wait();
    }
    m_cleanWorker = nullptr;
    if (m_cleanThread) {
        m_cleanThread->deleteLater();
        m_cleanThread = nullptr;
    }
}

void AppController::updateCleanText()
{
    if (!m_cleanReport) {
        m_cleanText.clear();
        return;
    }
    const auto &r = *m_cleanReport;
    m_cleanText = tr("删除孤立节点 %1 个；合并重复节点 %2 个（%3 组）；接上悬挂端点 %4 个"
                     "（其中 %5 个直接并入既有节点）；删除退化路径 %6 条")
                      .arg(r.removedIsolatedNodes)
                      .arg(r.mergedDuplicateNodes)
                      .arg(r.mergedDuplicateGroups)
                      .arg(r.snappedEndpoints)
                      .arg(r.joinedToExistingNodes)
                      .arg(r.removedWays);
    if (r.promotedMultilingualNames || r.normalizedOnewayTags
        || r.fixedRoundaboutOneway || r.fixedMotorwayOneway) {
        m_cleanText += tr("\n属性修复：补全多语言主名称 %1 条；规范非法单行标签 %2 条；"
                          "修正环岛单行 %3 条；修正高速单行 %4 条")
                           .arg(r.promotedMultilingualNames)
                           .arg(r.normalizedOnewayTags)
                           .arg(r.fixedRoundaboutOneway)
                           .arg(r.fixedMotorwayOneway);
    }

    QStringList skipped;
    if (r.skippedUnconfirmed > 0)
        skipped.append(tr("合法尽头路 %1 条").arg(r.skippedUnconfirmed));
    if (r.skippedNonRoad > 0)
        skipped.append(tr("非道路路径 %1 条").arg(r.skippedNonRoad));
    if (r.skippedStructured > 0)
        skipped.append(tr("立交（桥/隧道）%1 条").arg(r.skippedStructured));
    if (r.skippedStale > 0)
        skipped.append(tr("报告过期端点 %1 个").arg(r.skippedStale));
    if (r.unresolvedEndpoints > 0)
        skipped.append(tr("半径内无道路 %1 个").arg(r.unresolvedEndpoints));
    if (!skipped.isEmpty())
        m_cleanText += tr("\n按策略未处理：%1").arg(skipped.join(QStringLiteral("，")));

    if (m_topologyReport) {
        m_cleanText += tr("\n清洗后复检：悬挂边 %1（确认断链 %2）、孤立节点 %3、重复节点 %4 组")
                           .arg(m_topologyReport->danglingCount)
                           .arg(m_topologyReport->danglingConfirmedCount)
                           .arg(m_topologyReport->isolatedCount)
                           .arg(m_topologyReport->duplicateGroupCount);
    }
    if (m_attributeReport) {
        m_cleanText += tr("\n属性复检：道路缺名 %1、等级建议 %2、单行待核实 %3")
                           .arg(m_attributeReport->counts[0])
                           .arg(m_attributeReport->counts[1])
                           .arg(m_attributeReport->counts[2]);
    }
    if (r.truncated)
        m_cleanText += tr("\n注意：问题明细超过单次上限已截断，本次只处理了清单内的部分，"
                          "再运行一次可继续清洗剩余问题");
}

QStringList AppController::checkedExportFiles() const
{
    QStringList paths;
    for (const auto &layer : m_fileLayers)
        if (layer.visible)
            paths.append(layer.path);
    return paths;
}

QStringList AppController::unexportedModifiedLayers() const
{
    QStringList names;
    for (const auto &layer : m_fileLayers)
        if (!layer.visible && layer.modified)
            names.append(QFileInfo(layer.path).fileName());
    return names;
}

QStringList AppController::spatialExportSources() const
{
    auto sources = checkedExportFiles();
    for (const auto &layer : m_vectorLayers)
        if (layer.visible && layer.derived && layer.data) sources.append(layer.id);
    return sources;
}

void AppController::exportSpatial(const osm::io::SpatialTarget &target)
{
    startExport(target.kind == osm::io::SpatialTarget::Spatialite ? target.path : tr("PostgreSQL %1:%2/%3 (%4)").arg(target.host).arg(target.port).arg(target.database, target.schema), &target);
}

void AppController::exportTo(const QUrl &saveUrl)
{
    startExport(saveUrl.isLocalFile() ? saveUrl.toLocalFile() : saveUrl.toString(), nullptr);
}

void AppController::startExport(const QString &outputPath, const osm::io::SpatialTarget *target)
{
    // 以前这里是静默 return：用户点了导出、什么都没发生，而磁盘上留着上一次
    // 导出的内容（很可能是清洗前的），看上去就像「导出没生效」
    if (busy()) {
        emit exportFailed(tr("有任务正在运行（解析/检查/清洗/导出），请等它结束后再导出。"));
        return;
    }
    const auto suffix = QFileInfo(outputPath).suffix().toLower();
    const bool spatial = target || suffix == "geojson" || suffix == "sqlite";
    const auto sources = (spatial || suffix == "osmnav") ? spatialExportSources() : checkedExportFiles();
    if (sources.isEmpty()) {
        emit exportFailed(tr("请先勾选左侧需要导出的文件图层。"));
        return;
    }
    for (const auto &layer : m_fileLayers) {
        if (layer.visible && (!layer.data || !layer.error.isEmpty())) {
            emit exportFailed(tr("勾选的文件尚未成功解析：%1。请重新解析或取消勾选。").arg(layer.path));
            return;
        }
    }
    if (outputPath.isEmpty()) {
        emit exportFailed(tr("未选择导出文件"));
        return;
    }

    for (const auto &layer : m_fileLayers) {
        const QFileInfo source(layer.path), output(outputPath);
        if (source.absoluteFilePath().compare(output.absoluteFilePath(),Qt::CaseInsensitive)==0 ||
            (output.exists()&&source.canonicalFilePath()==output.canonicalFilePath())) {
            emit exportFailed(tr("不能覆盖工作区中的源文件，请选择新的导出文件名。"));return;
        }
    }
    m_exportLayerIds.clear();
    if (!spatial && suffix != "osmnav")
        for (const auto &layer : m_fileLayers) if (layer.visible) m_exportLayerIds.append(layer.id);
    const bool navigationExport = QFileInfo(outputPath).suffix().compare(
        QLatin1String("osmnav"), Qt::CaseInsensitive) == 0;
    const QString outputSuffix = QFileInfo(outputPath).suffix().toLower();
    const bool sqliteExport = outputSuffix == QLatin1String("sqlite")
        || outputSuffix == QLatin1String("sqlite3");
    setTaskPhase(sqliteExport ? tr("导出 SQLite 导航数据库")
                  : navigationExport ? tr("导出标准化导航数据") : tr("导出文件"));
    m_busy = true;
    emit busyChanged();
    m_progress = 0;
    emit progressChanged();

    m_exportWorker = new ExportWorker;
    m_exportWorker->setSourceFiles(sources);
    // 快照按路径挂上去：凡是「已被编辑或已自动清洗」的图层，导出时都用工作区
    // 那份数据，而不是回源文件重新读一遍。漏掉一条就会导出原始数据
    QHash<QString, std::shared_ptr<const osm::OsmData>> snapshots;
    for (const auto &layer : m_fileLayers)
        if (layer.visible && layer.editedData) snapshots.insert(layer.path, layer.editedData);
    if (target) m_exportWorker->setSpatialTarget(*target);
    QHash<QString, QString> crs;
    if (spatial || suffix == "osmnav") {
        for (const auto &layer : m_vectorLayers) {
            if (!layer.visible || !layer.derived || !layer.data) continue;
            snapshots.insert(layer.id, layer.data);
            crs.insert(layer.id, layer.crsAuthId);
        }
    }
    m_exportWorker->setLayerCrs(crs);
    connect(m_exportWorker, &ExportWorker::reportReady, this, &AppController::spatialReport);
    m_exportWorker->setSnapshots(snapshots);
    m_exportWorker->setOutputFile(outputPath);
    m_exportThread = new QThread(this);
    m_exportWorker->moveToThread(m_exportThread);
    connect(m_exportThread, &QThread::started, m_exportWorker, &ExportWorker::run);
    connect(m_exportWorker, &ExportWorker::progressChanged, this, &AppController::onExportProgress);
    connect(m_exportWorker, &ExportWorker::exportFinished, this, &AppController::onExportFinished);
    connect(m_exportWorker, &ExportWorker::exportFailed, this, &AppController::onExportFailed);
    // 生命周期与 parse() 中 ParseWorker 相同：worker 在其所属线程释放
    connect(m_exportWorker, &ExportWorker::exportFinished, m_exportWorker, &QObject::deleteLater);
    connect(m_exportWorker, &ExportWorker::exportFailed, m_exportWorker, &QObject::deleteLater);
    connect(m_exportWorker, &ExportWorker::exportFinished, m_exportThread, &QThread::quit);
    connect(m_exportWorker, &ExportWorker::exportFailed, m_exportThread, &QThread::quit);
    m_exportThread->start();
}

void AppController::importNavigationToPostgres(const osm::nav::PostgresImportOptions &options)
{
    if (busy()) {
        emit exportFailed(tr("有任务正在运行，请等它结束后再导入数据库。"));
        return;
    }
    const auto sources = checkedExportFiles();
    if (sources.isEmpty()) {
        emit exportFailed(tr("请先勾选左侧需要导入数据库的文件图层。"));
        return;
    }
    for (const auto &layer : m_fileLayers) {
        if (layer.visible && (!layer.data || !layer.error.isEmpty())) {
            emit exportFailed(tr("勾选的文件尚未成功解析：%1。").arg(layer.path));
            return;
        }
    }
    m_exportLayerIds.clear();
    for (const auto &layer : m_fileLayers)
        if (layer.visible) m_exportLayerIds.append(layer.id);
    setTaskPhase(tr("导入导航数据到 PostgreSQL"));
    m_busy = true;
    emit busyChanged();
    m_progress = 0;
    emit progressChanged();

    m_exportWorker = new ExportWorker;
    m_exportWorker->setSourceFiles(sources);
    QHash<QString, std::shared_ptr<const osm::OsmData>> snapshots;
    for (const auto &layer : m_fileLayers)
        if (layer.visible && layer.editedData) snapshots.insert(layer.path, layer.editedData);
    m_exportWorker->setSnapshots(snapshots);
    m_exportWorker->setPostgresTarget(options);
    m_exportThread = new QThread(this);
    m_exportWorker->moveToThread(m_exportThread);
    connect(m_exportThread, &QThread::started, m_exportWorker, &ExportWorker::run);
    connect(m_exportWorker, &ExportWorker::progressChanged, this, &AppController::onExportProgress);
    connect(m_exportWorker, &ExportWorker::exportFinished, this, &AppController::onExportFinished);
    connect(m_exportWorker, &ExportWorker::exportFailed, this, &AppController::onExportFailed);
    connect(m_exportWorker, &ExportWorker::exportFinished, m_exportWorker, &QObject::deleteLater);
    connect(m_exportWorker, &ExportWorker::exportFailed, m_exportWorker, &QObject::deleteLater);
    connect(m_exportWorker, &ExportWorker::exportFinished, m_exportThread, &QThread::quit);
    connect(m_exportWorker, &ExportWorker::exportFailed, m_exportThread, &QThread::quit);
    m_exportThread->start();
void AppController::openNavigation(const QString &path)
{
    if (busy() || editing()) return;
    m_navigationCancel.store(false);
    m_progress = 0;
    m_busy = true;
    setTaskPhase(tr("读取导航文件"));
    emit progressChanged();
    emit busyChanged();

    auto result = std::make_shared<app::VectorLayerResult>();
    m_navigationThread = QThread::create([this, path, result] {
        try {
            *result = app::buildNavigationLayer(path, &m_navigationCancel, [this](double progress) {
                QMetaObject::invokeMethod(this, [this, progress] {
                    if (!m_navigationThread) return;
                    m_progress = int(progress * 100);
                    emit progressChanged();
                }, Qt::QueuedConnection);
            });
        } catch (const std::exception &error) {
            result->error = QString::fromUtf8(error.what());
        }
    });
    m_navigationThread->setParent(this);
    connect(m_navigationThread, &QThread::finished, this, [this, result] {
        m_navigationThread->deleteLater();
        m_navigationThread = nullptr;
        m_busy = false;
        emit busyChanged();
        if (m_navigationCancel.load()) {
            emit navigationOpenFailed(tr("已取消导航文件读取"));
            return;
        }
        if (!result->ok()) {
            emit navigationOpenFailed(result->error.isEmpty() ? tr("无法创建导航显示图层") : result->error);
            return;
        }
        app::VectorLayer layer;
        layer.id = result->layerId;
        layer.name = result->displayName;
        layer.source = result->sourceText;
        layer.crsAuthId = result->crsAuthId;
        layer.geometryType = result->geometryTypeName;
        layer.featureCount = result->importedCount;
        layer.navigation = true;
        layer.scene = result->scene;
        if (!addVectorLayer(layer)) {
            emit navigationOpenFailed(tr("无法登记导航图层"));
            return;
        }
        m_progress = 100;
        emit progressChanged();
        emit navigationOpened(layer.id, layer.scene->features.size(), layer.scene->points.size());
    });
    m_navigationThread->start();
}

void AppController::onExportProgress(int percent)
{
    m_progress = percent;
    emit progressChanged();
}

void AppController::onExportFinished(const QString &path, double elapsedMs, qint64 nodes,
                                     qint64 ways, qint64 relations, int workspaceLayers)
{
    for (auto &layer : m_fileLayers) if (m_exportLayerIds.contains(layer.id)) layer.unsaved = false;
    emit layersChanged();
    emit editingChanged();
    finishExportThread();
    m_busy = false;
    emit busyChanged();
    m_progress = 100;
    emit progressChanged();
    emit exportFinished(path, elapsedMs, nodes, ways, relations, workspaceLayers);
}

void AppController::onExportFailed(const QString &message)
{
    finishExportThread();
    m_busy = false;
    emit busyChanged();
    emit exportFailed(message);
}

void AppController::reprojectLayer(const QString &layerId, const QString &crsAuthId)
{
    if (busy()) {
        emit reprojectFailed(tr("有任务正在运行（解析/检查/清洗/导出/重投影），请等它结束后再试。"));
        return;
    }
    const int index = layerIndex(layerId);
    if (index < 0) {
        emit reprojectFailed(tr("找不到该图层，请刷新图层列表后重试。"));
        return;
    }
    const app::FileLayer &layer = m_fileLayers.at(index);
    if (!layer.error.isEmpty()) {
        emit reprojectFailed(tr("该图层解析失败过，无法重投影：%1").arg(layer.path));
        return;
    }
    if (crsAuthId.isEmpty()) {
        emit reprojectFailed(tr("未指定目标坐标系。"));
        return;
    }

    m_reprojectWorker = new ReprojectWorker;
    m_reprojectWorker->setSourceFile(layer.path);
    // 与导出口径一致：有工作区快照就转画布上看到的那份数据，不回源文件重读
    if (layer.editedData)
        m_reprojectWorker->setSnapshot(layer.editedData);
    m_reprojectWorker->setTargetCrs(crsAuthId);
    m_reprojectLayerId = layer.id;

    setTaskPhase(tr("重投影图层"));
    m_busy = true;
    emit busyChanged();
    m_progress = 0;
    emit progressChanged();

    m_reprojectThread = new QThread(this);
    m_reprojectWorker->moveToThread(m_reprojectThread);
    connect(m_reprojectThread, &QThread::started, m_reprojectWorker, &ReprojectWorker::run);
    connect(m_reprojectWorker, &ReprojectWorker::progressChanged,
            this, &AppController::onReprojectProgress);
    connect(m_reprojectWorker, &ReprojectWorker::finished,
            this, &AppController::onReprojectFinished);
    connect(m_reprojectWorker, &ReprojectWorker::failed,
            this, &AppController::onReprojectFailed);
    // 与导出/解析相同的生命周期：worker 在自己的线程里释放
    connect(m_reprojectWorker, &ReprojectWorker::finished, m_reprojectWorker, &QObject::deleteLater);
    connect(m_reprojectWorker, &ReprojectWorker::failed, m_reprojectWorker, &QObject::deleteLater);
    connect(m_reprojectWorker, &ReprojectWorker::finished, m_reprojectThread, &QThread::quit);
    connect(m_reprojectWorker, &ReprojectWorker::failed, m_reprojectThread, &QThread::quit);
    m_reprojectThread->start();
}

bool AppController::vectorLayerHasData(const QString &layerId) const
{
    for (const auto &layer : m_vectorLayers)
        if (layer.id == layerId)
            return layer.data != nullptr;
    return false;
}

void AppController::exportVectorLayer(const QString &layerId, const QUrl &saveUrl)
{
    if (busy()) {
        emit vectorLayerExportFailed(tr("有任务正在运行，请等它结束后再导出。"));
        return;
    }
    const app::VectorLayer *layer = nullptr;
    for (const auto &candidate : m_vectorLayers) {
        if (candidate.id == layerId) {
            layer = &candidate;
            break;
        }
    }
    if (!layer) {
        emit vectorLayerExportFailed(tr("找不到该图层。"));
        return;
    }
    if (!layer->data) {
        emit vectorLayerExportFailed(tr("该图层没有可导出的内存数据；请重新执行一次重投影。"));
        return;
    }
    const QString outputPath = saveUrl.isLocalFile() ? saveUrl.toLocalFile() : saveUrl.toString();
    if (outputPath.isEmpty()) {
        emit vectorLayerExportFailed(tr("未选择输出文件。"));
        return;
    }

    // 派生图层的源文件不允许被导出覆盖（写进去的会是一张点表，不是 OSM）
    QString protectedPath;
    for (const auto &file : m_fileLayers) {
        if (file.id == layer->sourceLayerId) {
            protectedPath = file.path;
            break;
        }
    }

    m_layerExportWorker = new LayerExportWorker;
    m_layerExportWorker->setData(layer->data);
    m_layerExportWorker->setCrsText(layer->crsAuthId);
    if (const core::CrsSpec *spec = core::findCrs(layer->crsAuthId))
        m_layerExportWorker->setProjected(spec->isProjected());
    m_layerExportWorker->setOutputFile(outputPath);
    m_layerExportWorker->setProtectedPath(protectedPath);

    setTaskPhase(tr("导出图层"));
    m_busy = true;
    emit busyChanged();
    m_progress = 0;
    emit progressChanged();

    m_layerExportThread = new QThread(this);
    m_layerExportWorker->moveToThread(m_layerExportThread);
    connect(m_layerExportThread, &QThread::started, m_layerExportWorker, &LayerExportWorker::run);
    connect(m_layerExportWorker, &LayerExportWorker::progressChanged,
            this, &AppController::onVectorLayerExportProgress);
    connect(m_layerExportWorker, &LayerExportWorker::finished,
            this, &AppController::onVectorLayerExportFinished);
    connect(m_layerExportWorker, &LayerExportWorker::failed,
            this, &AppController::onVectorLayerExportFailed);
    connect(m_layerExportWorker, &LayerExportWorker::finished, m_layerExportWorker, &QObject::deleteLater);
    connect(m_layerExportWorker, &LayerExportWorker::failed, m_layerExportWorker, &QObject::deleteLater);
    connect(m_layerExportWorker, &LayerExportWorker::finished, m_layerExportThread, &QThread::quit);
    connect(m_layerExportWorker, &LayerExportWorker::failed, m_layerExportThread, &QThread::quit);
    m_layerExportThread->start();
}

int AppController::detectLayerDatum(const QString &layerId, QString *reason) const
{
    const int index = layerIndex(layerId);
    if (index < 0) {
        if (reason)
            *reason = tr("图层已不在工作区");
        return -1;
    }
    const app::FileLayer &layer = m_fileLayers.at(index);
    if (!layer.error.isEmpty()) {
        if (reason)
            *reason = layer.error;
        return -1;
    }
    if (layer.scene && layer.scene->bounds.valid) {
        const osm::Bounds &bounds = layer.scene->bounds;
        if ((std::max)(std::abs(bounds.minLon), std::abs(bounds.maxLon)) > 180.0
            || (std::max)(std::abs(bounds.minLat), std::abs(bounds.maxLat)) > 90.0) {
            if (reason)
                *reason = tr("范围超出经纬度（|经度| > 180° 或 |纬度| > 90°），"
                             "疑似 EPSG:3857 等投影坐标的米制值，不能按基准面转换");
            return -1;
        }
    }
    if (reason)
        *reason = tr("按 OSM 规范（lat/lon 恒为 WGS84）自动识别");
    return int(core::GeoDatum::Wgs84);
}

void AppController::onReprojectProgress(int percent)
{
    m_progress = percent;
    emit progressChanged();
    emit reprojectProgress(percent);
}

void AppController::onReprojectFinished(const app::ReprojectResult &result)
{
    finishReprojectThread();
    m_busy = false;
    emit busyChanged();
    m_progress = 100;
    emit progressChanged();

    // 与 QGIS 的 Reproject Layer 一致：结果是一张新的内存图层（完整数据 +
    // 完整场景），不是一次性 CSV。导出由用户在图层列表里另行触发。
    app::VectorLayer layer;
    layer.id = QStringLiteral("reprojected:%1:%2").arg(m_reprojectLayerId, result.crsAuthId);
    layer.name = tr("%1 → %2（重投影）")
                     .arg(QFileInfo(result.sourcePath).fileName(), result.crsName);
    layer.source = tr("由 %1 重投影得到，目标坐标系 %2（%3）；只读内存图层，"
                      "导出时写盘，源文件不改")
                       .arg(QFileInfo(result.sourcePath).fileName(), result.crsName,
                            result.crsAuthId);
    layer.crsAuthId = result.crsAuthId;
    layer.geometryType = result.wayCount > 0 ? QStringLiteral("LineString") : QStringLiteral("Point");
    layer.featureCount = result.nodeCount + result.wayCount;
    layer.visible = true;
    layer.scene = result.scene;
    layer.data = result.data;
    layer.derived = true;
    layer.sourceLayerId = m_reprojectLayerId;

    if (!addVectorLayer(layer)) {
        emit reprojectFailed(tr("无法把重投影结果加入图层列表。"));
        return;
    }
    emit reprojectFinished(layer.id, layer.name, result.nodeCount, result.wayCount,
                           result.elapsedMs, result.peakMemoryBytes);
}

void AppController::onReprojectFailed(const QString &message)
{
    finishReprojectThread();
    m_busy = false;
    emit busyChanged();
    emit reprojectFailed(message);
}

void AppController::finishReprojectThread()
{
    if (m_reprojectThread && m_reprojectThread->isRunning()) {
        m_reprojectThread->quit();
        m_reprojectThread->wait();
    }
    m_reprojectWorker = nullptr;
    if (m_reprojectThread) {
        m_reprojectThread->deleteLater();
        m_reprojectThread = nullptr;
    }
}

void AppController::onVectorLayerExportProgress(int percent)
{
    m_progress = percent;
    emit progressChanged();
    emit vectorLayerExportProgress(percent);
}

void AppController::onVectorLayerExportFinished(const QString &path, qint64 nodes, qint64 ways,
                                                qint64 relations, double elapsedMs,
                                                qint64 peakMemoryBytes)
{
    finishLayerExportThread();
    m_busy = false;
    emit busyChanged();
    m_progress = 100;
    emit progressChanged();
    emit vectorLayerExportFinished(path, nodes, ways, relations, elapsedMs, peakMemoryBytes);
}

void AppController::onVectorLayerExportFailed(const QString &message)
{
    finishLayerExportThread();
    m_busy = false;
    emit busyChanged();
    emit vectorLayerExportFailed(message);
}

void AppController::finishLayerExportThread()
{
    if (m_layerExportThread && m_layerExportThread->isRunning()) {
        m_layerExportThread->quit();
        m_layerExportThread->wait();
    }
    m_layerExportWorker = nullptr;
    if (m_layerExportThread) {
        m_layerExportThread->deleteLater();
        m_layerExportThread = nullptr;
    }
}

void AppController::finishExportThread()
{
    if (m_exportThread && m_exportThread->isRunning()) {
        m_exportThread->quit();
        m_exportThread->wait();
    }
    // worker 已通过 finished/failed -> deleteLater() 在工作线程中释放
    m_exportWorker = nullptr;
    if (m_exportThread) {
        m_exportThread->deleteLater();
        m_exportThread = nullptr;
    }
}

void AppController::clearStatistics()
{
    // main 分支为 QML 加的接口，随界面重做保留下来（QML 已删除，暂无调用方）。
    // 实现改为复用 resetStats()：原实现只重置了 statsText 与标签模型，而新界面
    // 的概览/图层/画布读的是 m_hasStats 与结构化计数，照原样会留下旧数值。
    if (m_busy)
        return;

    resetStats();
    saveActiveLayer();
    emit layersChanged();
    m_progress = 0;
    emit progressChanged();
    emit statsChanged();
    emit boundsChanged();
}

void AppController::onProgress(int percent)
{
    m_progress = percent;
    emit progressChanged();
}

void AppController::onParseFinished(std::shared_ptr<osm::OsmData> data,
                                    std::shared_ptr<const app::MapScene> scene,
                                    double elapsedMs, qint64 peakMemoryBytes)
{
    finishThread();
    resetTopology();
    resetAttributes();
    m_data = std::move(data);
    m_mapScene = std::move(scene);
    m_elapsedMs = elapsedMs;
    m_peakMemoryBytes = peakMemoryBytes;
    refreshStatistics();
    saveActiveLayer();
    const int index = layerIndex(m_activeLayerId);
    if (index >= 0) {
        auto &layer=m_fileLayers[index];layer.error.clear();
        layer.editedData.reset();layer.modified=false;layer.unsaved=false;
        layer.issueBaseline = {};
        layer.qualityBaseline = {};
    }
    // 重新解析后 editedData 被清空，撤销历史也随之失效
    clearEditHistory();
    m_busy = false;
    m_progress = 100;
    emit busyChanged();
    emit progressChanged();
    emit statsChanged();
    emit boundsChanged();
    emit layersChanged();
    emit parseFinished();
    if (m_batchLoading)
        QTimer::singleShot(0, this, &AppController::processNextFile);
}

void AppController::onParseFailed(const QString &message)
{
    finishThread();

    m_busy = false;
    emit busyChanged();
    const int index = layerIndex(m_activeLayerId);
    if (index >= 0)
        m_fileLayers[index].error = message;
    emit layersChanged();
    emit parseFailed(message);
    if (m_batchLoading)
        QTimer::singleShot(0, this, &AppController::processNextFile);
}

void AppController::finishThread()
{
    if (m_thread && m_thread->isRunning()) {
        m_thread->quit();
        m_thread->wait();
    }
    // worker 已通过 finished/failed -> deleteLater() 在工作线程中释放。
    m_worker = nullptr;
    if (m_thread) {
        m_thread->deleteLater();
        m_thread = nullptr;
    }
}


void AppController::resetAttributes()
{
    m_qualityReport = {};
    m_attributeReport.reset();
    m_attributesElapsedMs = 0;
    m_allChecksElapsedMs = 0;
}

void AppController::runAttributes()
{
    if (busy()) return;
    if (!hasStats() || m_filePath.isEmpty() || !QFileInfo::exists(m_filePath)) {
        emit attributesFailed(tr("请先选中并成功解析一个文件图层。")); return;
    }
    if (m_attributeReport) { emit attributesFinished(); return; }
    setTaskPhase(tr("属性分析准备"));
    m_busy = true; m_progress = 0;
    emit busyChanged(); emit progressChanged();
    auto *worker = new AttributeWorker;
    m_attributeWorker = worker;
    worker->setSourceFile(m_filePath);
    worker->setData(editableData());
    m_attributesThread = new QThread(this);
    worker->moveToThread(m_attributesThread);
    connect(m_attributesThread, &QThread::started, worker, &AttributeWorker::run);
    connect(worker, &AttributeWorker::phaseChanged, this, &AppController::setTaskPhase);
    connect(worker, &AttributeWorker::progressChanged, this, &AppController::onProgress);
    connect(worker, &AttributeWorker::finished, this,
            [this](std::shared_ptr<osm::qa::AttributeReport> report, double elapsed) {
        finishAttributesThread();
        m_attributeReport = std::move(report); m_attributesElapsedMs = elapsed;
        captureIssueBaseline();
        saveActiveLayer(); m_busy = false; m_progress = 100;
        emit busyChanged(); emit progressChanged(); emit attributesFinished();
    });
    connect(worker, &AttributeWorker::failed, this, [this](const QString &message) {
        finishAttributesThread(); m_busy = false;
        emit busyChanged(); emit attributesFailed(message);
    });
    connect(worker, &AttributeWorker::finished, worker, &QObject::deleteLater);
    connect(worker, &AttributeWorker::failed, worker, &QObject::deleteLater);
    connect(worker, &AttributeWorker::finished, m_attributesThread, &QThread::quit);
    connect(worker, &AttributeWorker::failed, m_attributesThread, &QThread::quit);
    m_attributesThread->start();
}

void AppController::finishAttributesThread()
{
    if (m_attributesThread && m_attributesThread->isRunning()) {
        m_attributesThread->quit(); m_attributesThread->wait();
    }
    m_attributeWorker = nullptr;
    if (m_attributesThread) { m_attributesThread->deleteLater(); m_attributesThread = nullptr; }
}

void AppController::updateTopologyText()
{
    m_topologyText = tr("悬挂边 %1（其中确认断链 %2） · 孤立节点 %3 · 重复节点 %4 组（涉及 %5 个节点）"
                        "\n扫描：节点 %6 / 路径 %7 / 关系 %8，检查耗时 %9 ms")
                         .arg(m_topologyReport->danglingCount)
                         .arg(m_topologyReport->danglingConfirmedCount)
                         .arg(m_topologyReport->isolatedCount)
                         .arg(m_topologyReport->duplicateGroupCount)
                         .arg(m_topologyReport->duplicateNodeCount)
                         .arg(m_topologyReport->scannedNodes)
                         .arg(m_topologyReport->scannedWays)
                         .arg(m_topologyReport->scannedRelations)
                         .arg(m_topologyElapsedMs, 0, 'f', 0);
    if (m_topologyReport->truncated)
        m_topologyText += tr("\n注意：问题明细超过上限已截断，上面的计数仍是全量真实值");

}

void AppController::setTaskPhase(const QString &phase)
{
    if (m_taskPhase == phase) return;
    m_taskPhase = phase; emit progressChanged();
}

void AppController::recheckAllChecks()
{
    if (busy())
        return;
    resetTopology();
    resetAttributes();
    runAllChecks();
}

void AppController::runAllChecks()
{
    if (busy()) return;
    if (!hasStats() || m_filePath.isEmpty()) {
        emit allChecksFailed(tr("请先选中并解析一个文件图层。")); return;
    }
    if (m_topologyReport && m_attributeReport && m_qualityReport.ok()) { emit allChecksFinished(); return; }
    setTaskPhase(tr("准备一键运行六项检查"));
    m_busy = true; m_progress = 0; emit busyChanged(); emit progressChanged();
    auto *worker = new AllChecksWorker;
    worker->setSourceFile(m_filePath);
    worker->setData(editableData());
    worker->setExisting(m_topologyReport, m_attributeReport);
    auto qualityOptions = this->qualityOptions();
    const auto baseline = qualityBaseline();
    // Keep time fixed within a layer's before/after comparison.
    if (baseline.ok()) qualityOptions.evaluatedAt = baseline.evaluatedAt;
    worker->setQualityOptions(qualityOptions);
    m_allChecksWorker = worker;
    m_allChecksThread = new QThread(this); worker->moveToThread(m_allChecksThread);
    connect(m_allChecksThread, &QThread::started, worker, &AllChecksWorker::run);
    connect(worker, &AllChecksWorker::progressChanged, this, &AppController::onProgress);
    connect(worker, &AllChecksWorker::phaseChanged, this, &AppController::setTaskPhase);
    connect(worker, &AllChecksWorker::finished, this, [this](std::shared_ptr<AllChecksResult> result) {
        finishAllChecksThread();
        if (!m_topologyReport) { m_topologyElapsedMs = result->topologyMs; m_topologyPeakMemoryBytes = -1; }
        if (!m_attributeReport) m_attributesElapsedMs = result->attributesMs;
        m_topologyReport = std::move(result->topology); m_attributeReport = std::move(result->attributes);
        m_qualityReport = std::move(result->quality);
        m_allChecksElapsedMs = result->totalMs; updateTopologyText(); saveActiveLayer();
        captureIssueBaseline();
        m_busy = false; m_progress = 100; emit busyChanged(); emit progressChanged(); emit allChecksFinished();
    });
    connect(worker, &AllChecksWorker::failed, this, [this](const QString &message) {
        finishAllChecksThread(); m_busy = false; emit busyChanged(); emit allChecksFailed(message);
    });
    connect(worker, &AllChecksWorker::finished, worker, &QObject::deleteLater);
    connect(worker, &AllChecksWorker::failed, worker, &QObject::deleteLater);
    connect(worker, &AllChecksWorker::finished, m_allChecksThread, &QThread::quit);
    connect(worker, &AllChecksWorker::failed, m_allChecksThread, &QThread::quit);
    m_allChecksThread->start();
}
void AppController::finishAllChecksThread()
{
    if (m_allChecksThread && m_allChecksThread->isRunning()) { m_allChecksThread->quit(); m_allChecksThread->wait(); }
    m_allChecksWorker = nullptr;
    if (m_allChecksThread) { m_allChecksThread->deleteLater(); m_allChecksThread = nullptr; }
}
