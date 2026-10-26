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
            layers.append({file.id, file.scene, file.elements});
    return layers;
}

osm::Bounds AppController::workspaceBounds(bool visibleOnly) const
{
    osm::Bounds bounds;
    for (const auto &file : m_fileLayers)
        if (file.scene && (!visibleOnly || (file.visible && file.elements != 0)))
            includeBounds(bounds, file.scene->bounds);
    return bounds;
}

bool AppController::activeLayerVisible() const
{
    const int index = layerIndex(m_activeLayerId);
    return index >= 0 && m_fileLayers[index].visible;
}
