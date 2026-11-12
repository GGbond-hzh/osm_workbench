#pragma once

#include "data/osm/osmdata.h"
#include <QPainterPath>
#include <QVector>
#include <atomic>
#include <memory>
#include <array>
#include <functional>

namespace app {

// Immutable display geometry shared between the parser thread and canvas.
// Coordinates stay in lon/lat so map features and QA markers use one transform.
struct MapFeature {
    enum Style { Land, Water, Building, Generic, Waterway, Railway, Road, MajorRoad };
    qint64 id = 0;
    QVector<osm::Tag> tags;
    qsizetype referenceCount = 0;
    QPainterPath path;
    std::array<QPainterPath, 2> overviewPaths;
    QRectF bounds;
    Style style = Generic;
    int layer = 1; // Node=0, Way=1, Relation=2
    bool area = false;
};

// 标签 → 绘制样式。地图构建与「转换结果叠加层」共用同一套判据，避免转换
// 出来的图层与原始图层配色不一致。
MapFeature::Style styleForTags(const QVector<osm::Tag> &tags);

struct MapScene {
    QVector<MapFeature> features;
    QHash<QString, qint64> tagKeyCounts;
    QVector<QPointF> points;
    QVector<qint64> pointIds;
    QHash<int, QVector<osm::Tag>> pointTags; // Only tagged nodes allocate a tag entry.
    osm::Bounds bounds;
    // 数据库图层（点表）没有「未标注节点」的概念，也不该受 OSM 的点密度保护
    // 限制——否则缩到全国范围时用户会以为表是空的。
    bool densePoints = false;
    static constexpr int GridSize = 64;
    QVector<QVector<int>> featureCells;
    QVector<QVector<int>> pointCells;
    QVector<int> largeFeatures;
    QVector<int> overviewFeatures;
    std::array<double, 2> overviewTolerances{};

    QVector<int> queryFeatures(const QRectF &viewport) const;
    QVector<int> queryPoints(const QRectF &viewport) const;
};

struct MapSceneLayer {
    QString id;
    std::shared_ptr<const MapScene> scene;
    int elements = 7;
    bool operator==(const MapSceneLayer &other) const
    { return id == other.id && scene == other.scene && elements == other.elements; }
};

// A selection shares immutable geometry, without retaining a second full OSM model.
struct MapSelection {
    QString fileId;
    std::shared_ptr<const MapScene> scene;
    int layer = -1;
    int index = -1;
    bool valid() const {
        return scene && index >= 0 && (layer == 0
            ? index < scene->pointIds.size() : index < scene->features.size());
    }
    qint64 id() const { return !valid() ? 0 : layer == 0 ? scene->pointIds[index] : scene->features[index].id; }
    QVector<osm::Tag> tags() const { return !valid() ? QVector<osm::Tag>{} : layer == 0
        ? scene->pointTags.value(index) : scene->features[index].tags; }
};

// Prepared once on the loading thread; never rebuilt while dragging the map.
bool prepareMapScene(MapScene &scene, std::atomic_bool *cancel = nullptr,
                     std::function<void(double)> progress = {});

// Returns null on cancellation. Missing references break lines rather than
// inventing connections; incomplete multipolygon rings are never filled.
std::shared_ptr<const MapScene> buildMapScene(const osm::OsmData &data,
                                             std::atomic_bool *cancel = nullptr,
                                             std::function<void(double)> progress = {}, int maxWorkers = 0);

} // namespace app
