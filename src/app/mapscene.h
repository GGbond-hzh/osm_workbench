#pragma once

#include "data/osm/osmdata.h"
#include "labelmodel.h"
#include "layerstyle.h"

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
    quint8 changeReasons = 0;
};

struct MapScene {
    QVector<MapFeature> features;
    QHash<QString, qint64> tagKeyCounts;
    QVector<QPointF> points;
    QVector<qint64> pointIds;
    QVector<quint8> pointChangeReasons;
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

    // 标注候选：prepareMapScene 阶段一次性抽好（见 labelmodel.h）。
    // 候选按 source 下标引用上面的 features / points，不复制几何。
    QVector<LabelCandidate> labels;
    QVector<QVector<int>> labelCells;
    QVector<int> labelLarge;

    QVector<int> queryFeatures(const QRectF &viewport) const;
    QVector<int> queryPoints(const QRectF &viewport) const;
    QVector<int> queryLabels(const QRectF &viewport) const;

    // 世界坐标矩形落在哪些网格单元里。featureCells / labelCells 共用同一口径，
    // 抽成静态函数避免两处各写一份索引规则后逐渐不一致。
    static QRect cellsFor(const osm::Bounds &bounds, const QRectF &rect);
};

struct MapSceneLayer {
    QString id;
    std::shared_ptr<const MapScene> scene;
    int elements = 7;
    /**
     * 该图层的符号系统。为空表示「内置默认样式」——由渲染线程按当前主题解析，
     * 因此主题切换不需要重建图层列表。指向不可变对象，可跨线程共享。
     */
    LayerStylePtr style;
    quint8 changeReasonMask = 0;
    enum class Version { None, Before, After };
    Version version = Version::None;

    bool includesPoint(int index) const {
        return !changeReasonMask || (scene->pointChangeReasons.value(index) & changeReasonMask);
    }
    bool includesFeature(const MapFeature &feature) const {
        return !changeReasonMask || (feature.changeReasons & changeReasonMask);
    }

    bool sameStyle(const MapSceneLayer &other) const
    {
        if (!style || !other.style)
            return style == other.style;
        return *style == *other.style;
    }
    bool operator==(const MapSceneLayer &other) const
    { return id == other.id && scene == other.scene && elements == other.elements
          && changeReasonMask == other.changeReasonMask && version == other.version && sameStyle(other); }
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

// Bounds can locate a partially resolved object. Fill is used only for complete areas.
struct MapObjectGeometry {
    osm::Bounds bounds;
    QPainterPath path;
    bool area = false;
    bool complete = true;
};

MapObjectGeometry mapObjectGeometry(const osm::OsmData &data, osm::RelationMember::Type type,
                                    qint64 id, std::atomic_bool *cancel = nullptr);

// Prepared once on the loading thread; never rebuilt while dragging the map.
bool prepareMapScene(MapScene &scene, std::atomic_bool *cancel = nullptr,
                     std::function<void(double)> progress = {});

/**
 * 一次坐标映射：输入数据里的 (lon, lat)，输出画布坐标（经纬度）。
 * 重投影图层把目标坐标存在 OsmData 里：EPSG:3857 是米制值，必须先反算回
 * 经纬度才能画在只有经纬度概念的画布上；基准面转换（GCJ02/BD09）的坐标
 * 本身就是度，传空即直通。必须是无状态、可并发调用的函数。
 */
using MapPointMapper = std::function<QPointF(double lon, double lat)>;

// Returns null on cancellation. Missing references break lines rather than
// inventing connections; incomplete multipolygon rings are never filled.
std::shared_ptr<const MapScene> buildMapScene(const osm::OsmData &data,
                                             std::atomic_bool *cancel = nullptr,
                                             std::function<void(double)> progress = {},
                                             int maxWorkers = 0,
                                             const MapPointMapper &mapPoint = {});

} // namespace app
