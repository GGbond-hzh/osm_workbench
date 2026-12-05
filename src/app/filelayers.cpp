#include "appcontroller.h"
#include "algo/stats/osmstats.h"
#include "io/datacache.h"
#include "tagcountmodel.h"
#include <QDir>
#include <QFileInfo>
#include <QTimer>
#include <algorithm>

namespace {
QString fileId(const QString &path)
{
    QFileInfo file(path);
    QString id = file.canonicalFilePath();
    if (id.isEmpty())
        id = file.absoluteFilePath();
    id = QDir::cleanPath(id);
#ifdef Q_OS_WIN
    id = id.toCaseFolded();
#endif
    return id;
}
void includeBounds(osm::Bounds &bounds, const osm::Bounds &other)
{
    if (!other.valid)
        return;
    if (!bounds.valid) {
        bounds = other;
        return;
    }
    bounds.minLon = std::min(bounds.minLon, other.minLon);
    bounds.minLat = std::min(bounds.minLat, other.minLat);
    bounds.maxLon = std::max(bounds.maxLon, other.maxLon);
    bounds.maxLat = std::max(bounds.maxLat, other.maxLat);
}
}

int AppController::layerIndex(const QString &id) const
{
    for (int i = 0; i < m_fileLayers.size(); ++i)
        if (m_fileLayers[i].id == id)
            return i;
    return -1;
}

QString AppController::fileLayerId(const QString &path) const
{
    if (path.isEmpty())
        return {};
    const QString id = fileId(path);
    return layerIndex(id) >= 0 ? id : QString();
}

app::IssueSnapshot AppController::issueSnapshot() const
{
    return app::makeIssueSnapshot(m_topologyReport.get(), m_attributeReport.get());
}

app::IssueSnapshot AppController::issueBaseline() const
{
    const int index = layerIndex(m_activeLayerId);
    return index >= 0 ? m_fileLayers[index].issueBaseline : app::IssueSnapshot{};
}

void AppController::captureIssueBaseline()
{
    const int index = layerIndex(m_activeLayerId);
    if (index < 0)
        return;
    auto &layer = m_fileLayers[index];
    if (layer.issueBaseline.complete())
        return;
    const auto snapshot = issueSnapshot();
    if (snapshot.complete())
        layer.issueBaseline = snapshot;
}

osm::qa::QualityReport AppController::qualityBaseline() const
{
    const int index = layerIndex(m_activeLayerId);
    return index >= 0 ? m_fileLayers[index].qualityBaseline : osm::qa::QualityReport{};
}

osm::qa::QualityOptions AppController::qualityOptions() const
{
    const int index = layerIndex(m_activeLayerId);
    auto options = index >= 0 ? m_fileLayers[index].qualityOptions : osm::qa::QualityOptions{};
    options.evaluatedAt = QDateTime::currentDateTimeUtc();
    return options;
}

bool AppController::setQualityOptions(const osm::qa::QualityOptions &options, QString *error)
{
    return setLayerQualityOptions(m_activeLayerId, options, error);
}

bool AppController::setLayerQualityOptions(const QString &id, const osm::qa::QualityOptions &options, QString *error)
{
    if (error) error->clear();
    QString message = osm::qa::validateQualityOptions(options);
    const int index = layerIndex(id);
    if (busy() || index < 0) message = tr("请在任务结束后选中一个文件图层设置评分参数。");
    if (!message.isEmpty()) { if (error) *error = message; return false; }
    auto normalized = options;
    double sum = 0; for (double w : normalized.weights) sum += w;
    for (double &w : normalized.weights) w /= sum;
    message = osm::qa::validateQualityOptions(normalized);
    if (!message.isEmpty()) { if (error) *error = message; return false; }
    for (auto &group : normalized.requiredTagGroups) {
        auto keys = group.split(QLatin1Char('|'));
        for (auto &key : keys) key = key.trimmed();
        keys.removeDuplicates(); group = keys.join(QLatin1Char('|'));
    }
    normalized.requiredTagGroups.removeDuplicates();
    auto &layer = m_fileLayers[index];
    const auto &old = layer.qualityOptions;
    if (normalized.profile == old.profile && normalized.requiredTagGroups == old.requiredTagGroups
        && normalized.weights == old.weights && normalized.freshnessHalfLifeDays == old.freshnessHalfLifeDays
        && normalized.recentDays == old.recentDays && normalized.staleDays == old.staleDays
        && normalized.evidenceFile == old.evidenceFile && normalized.roadRegion == old.roadRegion
        && normalized.roadToleranceMeters == old.roadToleranceMeters) return true;
    layer.qualityOptions = normalized;
    // A different scoring configuration establishes a new baseline, even with cached checks.
    layer.quality = {}; layer.qualityBaseline = {};
    if (id == m_activeLayerId) { m_qualityReport = {}; emit statsChanged(); }
    emit qualityOptionsChanged();
    return true;
}

void AppController::saveActiveLayer()
{
    const int index = layerIndex(m_activeLayerId);
    if (index < 0)
        return;
    auto &layer = m_fileLayers[index];
    layer.data = m_data;
    layer.scene = m_mapScene;
    layer.elapsedMs = m_elapsedMs;
    layer.peakMemoryBytes = m_peakMemoryBytes;
    layer.topology = m_topologyReport;
    layer.quality = m_qualityReport;
    if (m_qualityReport.ok() && !layer.qualityBaseline.ok()) layer.qualityBaseline = m_qualityReport;
    layer.attributes = m_attributeReport;
    layer.attributesElapsedMs = m_attributesElapsedMs;
    layer.allChecksElapsedMs = m_allChecksElapsedMs;
    layer.topologyText = m_topologyText;
    layer.topologyElapsedMs = m_topologyElapsedMs;
    layer.topologyPeakMemoryBytes = m_topologyPeakMemoryBytes;
}

void AppController::refreshStatistics()
{
    if (!m_data)
        return;
    const auto stats = osm::computeStats(*m_data);
    m_hasStats = true;
    m_nodeCount = stats.nodeCount;
    m_wayCount = stats.wayCount;
    m_relationCount = stats.relationCount;
    m_bounds = m_data->bounds;
    m_statsText = tr("节点数: %1\n路径数: %2\n关系数: %3\n解析耗时: %4 ms")
        .arg(stats.nodeCount).arg(stats.wayCount).arg(stats.relationCount).arg(m_elapsedMs, 0, 'f', 0);
    m_statsText += m_peakMemoryBytes >= 0
        ? tr("\n解析内存占用: %1 MB").arg(m_peakMemoryBytes / 1048576.0, 0, 'f', 2)
        : tr("\n解析内存占用: 不可用");
    QList<QPair<QString, qint64>> rows;
    for (int i = 0; i < std::min<qsizetype>(20, stats.tagKeyCounts.size()); ++i)
        rows.append({stats.tagKeyCounts[i].key, stats.tagKeyCounts[i].count});
    m_tagModel->setRows(rows);
}

void AppController::restoreActiveLayer()
{
    resetStats();
    m_filePath.clear();
    m_fileSizeBytes = 0;
    const int index = layerIndex(m_activeLayerId);
    if (index >= 0) {
        const auto &layer = m_fileLayers[index];
        m_filePath = layer.path;
        m_fileSizeBytes = QFileInfo(layer.path).size();
        m_data = layer.data;
        m_mapScene = layer.scene;
        m_elapsedMs = layer.elapsedMs;
        m_peakMemoryBytes = layer.peakMemoryBytes;
        refreshStatistics();
        m_topologyReport = layer.topology;
        m_qualityReport = layer.quality;
        m_attributeReport = layer.attributes;
        m_attributesElapsedMs = layer.attributesElapsedMs;
        m_allChecksElapsedMs = layer.allChecksElapsedMs;
        m_topologyText = layer.topologyText;
        m_topologyElapsedMs = layer.topologyElapsedMs;
        m_topologyPeakMemoryBytes = layer.topologyPeakMemoryBytes;
    }
    m_progress = m_hasStats ? 100 : 0;
    emit filePathChanged();
    emit statsChanged();
    emit boundsChanged();
    emit progressChanged();
    emit activeLayerChanged();
}

bool AppController::activateLayer(const QString &id)
{
    if (m_busy || m_batchLoading || layerIndex(id) < 0)
        return false;
    if (m_activeLayerId == id)
        return true;
    if (m_editing) {emit editFailed(tr("请先停止编辑，再切换文件图层。已应用的修改会保留在工作区。"));emit activeLayerChanged();return false;}
    saveActiveLayer();
    m_activeLayerId = id;
    restoreActiveLayer();
    return true;
}

void AppController::setFilePath(const QString &path)
{
    if (m_busy || m_batchLoading)
        return;
    if (path.isEmpty()) {
        clearFile();
        return;
    }
    const QString id = fileId(path);
    if (layerIndex(id) < 0) {
        app::FileLayer layer;
        layer.id = id;
        layer.path = QFileInfo(path).absoluteFilePath();
        m_fileLayers.append(std::move(layer));
        activateLayer(id);
        emit layersChanged();
    } else {
        activateLayer(id);
    }
}

bool AppController::addFiles(const QStringList &paths)
{
    if (m_busy || m_batchLoading || paths.isEmpty())
        return false;
    if (m_editing) {emit editFailed(tr("请先停止编辑，再添加其他文件。"));return false;}
    for (const auto &path : paths) {
        const QString id = fileId(path);
        int index = layerIndex(id);
        if (index < 0) {
            app::FileLayer layer;
            layer.id = id;
            layer.path = QFileInfo(path).absoluteFilePath();
            m_fileLayers.append(std::move(layer));
            index = int(m_fileLayers.size()) - 1;
        }
        // Reopening an already parsed file selects it without loading it twice.
        if (!m_fileLayers[index].data && !m_pendingFiles.contains(id))
            m_pendingFiles.append(id);
    }
    if (m_pendingFiles.isEmpty()) {
        activateLayer(fileId(paths.last()));
        emit layersChanged();
        return true;
    }
    m_batchLoading = true;
    emit layersChanged();
    processNextFile();
    return true;
}

void AppController::processNextFile()
{
    if (m_busy)
        return;
    if (m_pendingFiles.isEmpty()) {
        m_batchLoading = false;
        emit busyChanged();
        emit layersChanged();
        emit filesLoadFinished();
        return;
    }
    const auto id = m_pendingFiles.takeFirst();
    if (layerIndex(id) < 0) {
        QTimer::singleShot(0, this, &AppController::processNextFile);
        return;
    }
    saveActiveLayer();
    m_activeLayerId = id;
    restoreActiveLayer();
    parse();
}

void AppController::clearFile()
{
    removeFileLayer(m_activeLayerId);
}

bool AppController::removeFileLayer(const QString &id, bool discardChanges)
{
    if (m_busy || m_batchLoading)
        return false;
    const int index = layerIndex(id);
    if (index < 0)
        return false;
    if (!discardChanges && m_fileLayers[index].unsaved) {
        emit editFailed(tr("图层存在尚未导出的编辑。请先导出，或确认放弃修改后再移除。")); return false;
    }
    const bool active = id == m_activeLayerId;
    if (active) stopEditing();
    osm::io::discardParsedData(m_fileLayers[index].path);
    m_fileLayers.removeAt(index);
    // 该图层重投影出的内存图层一并移除：源没了，留着它只会误导
    const QString prefix = QStringLiteral("reprojected:%1:").arg(id);
    for (int i = m_vectorLayers.size(); i-- > 0;)
        if (m_vectorLayers.at(i).derived
            && (m_vectorLayers.at(i).sourceLayerId == id
                || m_vectorLayers.at(i).id.startsWith(prefix)))
            m_vectorLayers.removeAt(i);
    if (active) {
        m_activeLayerId = m_fileLayers.isEmpty() ? QString() : m_fileLayers.last().id;
        restoreActiveLayer();
    }
    emit layersChanged();
    return true;
}

void AppController::clearWorkspace(bool discardChanges)
{
    if (m_busy || m_batchLoading)
        return;
    if (!discardChanges && hasUnsavedEdits()) {
        emit editFailed(tr("工作区存在尚未导出的编辑。请先导出或确认放弃修改。")); return;
    }
    stopEditing();
    osm::io::discardParsedData();
    m_fileLayers.clear();
    m_vectorLayers.clear();
    m_pendingFiles.clear();
    m_activeLayerId.clear();
    restoreActiveLayer();
    emit layersChanged();
}

void AppController::setFileLayerVisible(const QString &id, bool visible)
{
    const int index = layerIndex(id);
    if (index < 0 || m_fileLayers[index].visible == visible)
        return;
    m_fileLayers[index].visible = visible;
    emit layersChanged();
}

void AppController::setFileLayerElementVisible(const QString &id, int element, bool visible)
{
    const int index = layerIndex(id);
    if (index < 0 || element < 0 || element > 2)
        return;
    int &mask = m_fileLayers[index].elements;
    const int updated = visible ? mask | (1 << element) : mask & ~(1 << element);
    if (mask != updated) {
        mask = updated;
        emit layersChanged();
    }
}

void AppController::moveFileLayer(const QString &id, int offset)
{
    if (m_busy || m_batchLoading)
        return;
    const int index = layerIndex(id);
    const int destination = index + offset;
    if (index < 0 || destination < 0 || destination >= m_fileLayers.size())
        return;
    m_fileLayers.move(index, destination);
    emit layersChanged();
}

QVector<app::MapSceneLayer> AppController::visibleMapLayers() const
{
    QVector<app::MapSceneLayer> layers;
    for (const auto &file : m_fileLayers)
        if (file.visible && file.scene && file.elements != 0)
            layers.append({file.id, file.scene, file.elements, file.style});
    // 数据库图层画在文件图层之上：它们是用户刚刚显式导入的对象。
    for (const auto &vector : m_vectorLayers)
        if (vector.visible && vector.scene)
            layers.append({vector.id, vector.scene, 7, vector.style});
    return layers;
}

osm::Bounds AppController::workspaceBounds(bool visibleOnly) const
{
    osm::Bounds bounds;
    for (const auto &file : m_fileLayers)
        if (file.scene && (!visibleOnly || (file.visible && file.elements != 0)))
            includeBounds(bounds, file.scene->bounds);
    for (const auto &vector : m_vectorLayers)
        if (vector.scene && (!visibleOnly || vector.visible))
            includeBounds(bounds, vector.scene->bounds);
    return bounds;
}

// ---- 数据库图层 ----

bool AppController::addVectorLayer(const app::VectorLayer &layer)
{
    if (layer.id.isEmpty() || !layer.scene)
        return false;
    for (auto &existing : m_vectorLayers) {
        if (existing.id != layer.id)
            continue;
        // 同一张表重复导入：原位替换，保持图层顺序与可见性语义由调用方决定。
        existing = layer;
        emit layersChanged();
        return true;
    }
    m_vectorLayers.append(layer);
    emit layersChanged();
    return true;
}

bool AppController::addPluginLayer(const app::VectorLayerResult &result, const QString &displayName)
{
    if (!result.ok())
        return false;
    app::VectorLayer layer;
    // id 用递增序号而不是名字：同名结果重复执行时是"新增一层"，
    // 而不是覆盖上一次的结果（曲线比原地替换更好对照）。
    layer.id = QStringLiteral("plugin:%1").arg(++m_pluginLayerSerial);
    layer.name = displayName;
    layer.source = result.sourceText;
    layer.crsAuthId = result.crsAuthId;
    layer.geometryType = result.geometryTypeName;
    layer.featureCount = result.importedCount;
    layer.scene = result.scene;
    layer.derived = true;   // 派生图层：不写进 .osmwp，重开工程按需重新生成
    if (!addVectorLayer(layer))
        return false;
    emit pluginLayerAdded(layer.id);
    return true;
}

bool AppController::removeVectorLayer(const QString &id)
{
    for (int i = 0; i < m_vectorLayers.size(); ++i) {
        if (m_vectorLayers.at(i).id != id)
            continue;
        m_vectorLayers.removeAt(i);
        emit layersChanged();
        return true;
    }
    return false;
}

void AppController::setVectorLayerVisible(const QString &id, bool visible)
{
    for (auto &layer : m_vectorLayers) {
        if (layer.id != id || layer.visible == visible)
            continue;
        layer.visible = visible;
        emit layersChanged();
        return;
    }
}

void AppController::moveVectorLayer(const QString &id, int offset)
{
    int index = -1;
    for (int i = 0; i < m_vectorLayers.size(); ++i)
        if (m_vectorLayers.at(i).id == id) {
            index = i;
            break;
        }
    const int destination = index + offset;
    if (index < 0 || destination < 0 || destination >= m_vectorLayers.size())
        return;
    m_vectorLayers.move(index, destination);
    emit layersChanged();
}

bool AppController::hasVectorLayer(const QString &id) const
{
    for (const auto &layer : m_vectorLayers)
        if (layer.id == id)
            return true;
    return false;
}

// ---- 图层样式 ----

app::LayerStyle AppController::layerStyle(const QString &id) const
{
    const int index = layerIndex(id);
    if (index >= 0 && m_fileLayers[index].style)
        return *m_fileLayers[index].style;
    for (const auto &layer : m_vectorLayers)
        if (layer.id == id && layer.style)
            return *layer.style;
    return app::defaultLayerStyle();
}

bool AppController::setLayerStyle(const QString &id, const app::LayerStyle &style)
{
    const auto assign = [&style](app::LayerStylePtr &target) {
        if (target && *target == style)
            return false;
        target = app::makeStylePtr(style);
        return true;
    };
    bool changed = false;
    const int index = layerIndex(id);
    if (index >= 0) {
        changed = assign(m_fileLayers[index].style);
    } else {
        for (auto &layer : m_vectorLayers)
            if (layer.id == id) {
                changed = assign(layer.style);
                break;
            }
    }
    // 图层样式属于工程配置：layersChanged 既让画布重绘，也让工程标记为未保存
    if (changed)
        emit layersChanged();
    return changed;
}

bool AppController::hasLayer(const QString &id) const
{
    return layerIndex(id) >= 0 || hasVectorLayer(id);
}

QString AppController::layerDisplayName(const QString &id) const
{
    const int index = layerIndex(id);
    if (index >= 0)
        return QFileInfo(m_fileLayers[index].path).fileName();
    for (const auto &layer : m_vectorLayers)
        if (layer.id == id)
            return layer.name;
    return {};
}

qint64 AppController::layerFeatureCount(const QString &id) const
{
    const int index = layerIndex(id);
    if (index >= 0) {
        const auto &layer = m_fileLayers[index];
        if (layer.data)
            return layer.data->summaryNodeCount + layer.data->summaryWayCount
                 + layer.data->summaryRelationCount;
        return layer.scene ? qint64(layer.scene->features.size()) + layer.scene->points.size()
                           : -1;
    }
    for (const auto &layer : m_vectorLayers)
        if (layer.id == id)
            return layer.featureCount;
    return -1;
}

bool AppController::activeLayerVisible() const
{
    const int index = layerIndex(m_activeLayerId);
    return index >= 0 && m_fileLayers[index].visible;
}
