// ============================================================================
// io/format/navdata.h —— 标准化导航数据的内存模型与 OSM 抽取规则
// 所属：src/core/io/format（osm_core 静态库）
//
// 作用：定义 .osmnav 的三类实体——路网 NavRoad、POI NavPoi、索引 NavIndex，
//       以及统一的文件元信息。buildNavDataset() 把现有的 osm::OsmData 规范化
//       成该模型，NavWriter/NavReader 只负责与磁盘格式互转。
// 思路：格式保持「可重建的派生数据」而不是 OSM 全量镜像。道路保留源 way ID、
//       等级、名称、单双向、km/h 限速、首尾拓扑节点和完整折线；POI 保留源
//       node ID、主分类、名称、地址和坐标；原始标签不重复落盘，避免同一份
//       OSM 数据出现两套互相漂移的属性真源。
// 调用：NavWriter、NavReader、osm_cli --nav 与 tst_navformat。
// ============================================================================

#pragma once

#include "data/osm/osmdata.h"

#include <QHash>
#include <QString>
#include <QStringList>
#include <QVector>

#include <array>

namespace osm::nav {

enum class NavElementKind : quint8 {
    Road = 1,
    Poi = 2,
};

enum class NavRoadDirection : quint8 {
    TwoWay = 0,
    Forward = 1,    ///< 沿 way 的 nd 顺序可通行
    Backward = 2,   ///< 沿 way 的 nd 逆序可通行
};

enum class NavRoadClass : quint8 {
    Unknown = 0,
    Motorway = 1,
    Trunk = 2,
    Primary = 3,
    Secondary = 4,
    Tertiary = 5,
    Residential = 6,
    Service = 7,
    LivingStreet = 8,
    Cycleway = 9,
    Footway = 10,
    Pedestrian = 11,
    Path = 12,
    Track = 13,
    Other = 255,
};

enum class NavPoiCategory : quint8 {
    Unknown = 0,
    Amenity = 1,
    Shop = 2,
    Tourism = 3,
    Leisure = 4,
    Office = 5,
    Healthcare = 6,
    Historic = 7,
    PublicTransport = 8,
    Other = 255,
};

inline constexpr quint16 kRoadFlagBridge = 0x0001u;
inline constexpr quint16 kRoadFlagTunnel = 0x0002u;
inline constexpr quint16 kRoadFlagRoundabout = 0x0004u;

struct NavBounds {
    bool valid = false;
    double minLat = 0.0;
    double minLon = 0.0;
    double maxLat = 0.0;
    double maxLon = 0.0;
};

struct NavPoint {
    qint64 nodeId = 0;
    double lon = 0.0;
    double lat = 0.0;
};

struct NavRoad {
    qint64 sourceWayId = 0;
    QString name;
    QString ref;
    QString highway;
    NavRoadClass roadClass = NavRoadClass::Unknown;
    NavRoadDirection direction = NavRoadDirection::TwoWay;
    quint16 speedLimitKph = 0;   ///< 0 表示未给出可用限速；单位统一为 km/h
    quint16 flags = 0;
    qint64 timestampMs = kUnknownTimestamp;
    QVector<NavPoint> points;    ///< 至少两个点，首尾节点即拓扑连接点

    bool isValid() const { return sourceWayId != 0 && points.size() >= 2; }
    qint64 startNodeId() const { return points.isEmpty() ? 0 : points.first().nodeId; }
    qint64 endNodeId() const { return points.isEmpty() ? 0 : points.last().nodeId; }
};

struct NavPoi {
    qint64 sourceNodeId = 0;
    QString name;
    NavPoiCategory category = NavPoiCategory::Unknown;
    QString categoryValue;
    QString address;
    double lon = 0.0;
    double lat = 0.0;
    qint64 timestampMs = kUnknownTimestamp;

    bool isValid() const { return sourceNodeId != 0; }
};

struct NavFileInfo {
    quint16 version = 1;
    quint32 flags = 0;
    quint64 fileSize = 0;
    qint64 createdAtMs = -1;
    NavBounds bounds;

    quint64 metadataOffset = 0;
    quint64 metadataLength = 0;
    quint64 roadSectionOffset = 0;
    quint64 roadSectionLength = 0;
    quint64 roadCount = 0;
    quint64 poiSectionOffset = 0;
    quint64 poiSectionLength = 0;
    quint64 poiCount = 0;
    quint64 idIndexOffset = 0;
    quint64 idIndexLength = 0;
    quint64 idIndexCount = 0;
    quint64 nameIndexOffset = 0;
    quint64 nameIndexLength = 0;
    quint64 nameIndexCount = 0;

    quint32 crsEpsg = 4326;
    quint8 axisOrder = 0;       ///< 0 = lon,lat
    quint8 projection = 0;      ///< 0 = 无投影（经纬度）
    std::array<double, 4> projectionParams{};

    QString sourceFile;
    QString generator;
    QHash<QString, QString> metadata;   ///< 除保留键外的附加元数据
};

struct NavIdIndexEntry {
    NavElementKind kind = NavElementKind::Road;
    qint64 sourceId = 0;
    quint64 recordOffset = 0;
    quint32 recordLength = 0;
    quint32 recordOrdinal = 0;
};

struct NavNameRef {
    NavElementKind kind = NavElementKind::Road;
    qint64 sourceId = 0;
    quint32 recordOrdinal = 0;

    friend bool operator==(const NavNameRef &a, const NavNameRef &b)
    {
        return a.kind == b.kind && a.sourceId == b.sourceId
            && a.recordOrdinal == b.recordOrdinal;
    }
};

struct NavIndex {
    QVector<NavIdIndexEntry> ids;
    QHash<qint64, NavIdIndexEntry> roadsById;
    QHash<qint64, NavIdIndexEntry> poisById;
    QHash<QString, QVector<NavNameRef>> names;

    const NavIdIndexEntry *findRoad(qint64 sourceWayId) const;
    const NavIdIndexEntry *findPoi(qint64 sourceNodeId) const;
    QVector<NavNameRef> refsForName(const QString &name) const;
};

struct NavDataset {
    NavFileInfo info;
    QVector<NavRoad> roads;
    QVector<NavPoi> pois;
};

struct NavBuildOptions {
    /// <0 表示构建时取当前 UTC；测试可传固定值以保证文件逐字节可复现。
    qint64 createdAtMs = -1;
    QString generator = QStringLiteral("osm_workbench 0.1");
};

struct NavBuildReport {
    qint64 scannedNodes = 0;
    qint64 scannedWays = 0;
    qint64 roadCandidates = 0;
    qint64 emittedRoads = 0;
    qint64 emittedPois = 0;
    qint64 skippedRoadWithoutHighway = 0;
    qint64 skippedRoadArea = 0;
    qint64 skippedRoadTooShort = 0;
    qint64 skippedRoadMissingNode = 0;
    qint64 skippedInvalidPoiCoordinate = 0;
};

QString roadClassName(NavRoadClass value);
QString poiCategoryName(NavPoiCategory value);
QString directionName(NavRoadDirection value);

/** UTF-8 名称索引的规范化形式：折叠上下文中空白并按 Unicode 忽略大小写。 */
QString normalizeNavName(const QString &name);

/**
 * 从 OSM 内存数据抽取导航数据集。
 *
 * 规则（与 docs/design/navigation-data-format.md 一一对应）：
 * - way 含非空 highway、不是 area=yes、至少两个有效且去重后的节点；
 * - 缺失任何节点引用的 way 整条跳过，不拼接断裂几何；
 * - POI 为带分类标签的 node，分类值保留原始 OSM 值；
 * - 结果按源 ID 排序，名称索引按规范化名称排序，保证相同输入得到相同字节。
 *
 * summaryOnly 数据没有完整要素，返回 false。部分不合规要素会被跳过，具体
 * 原因写入 report；只有无法构建整体数据集时才返回 false 并写 error。
 */
bool buildNavDataset(const OsmData &source, NavDataset &out,
                     NavBuildReport *report = nullptr,
                     QString *error = nullptr,
                     const NavBuildOptions &options = {});

} // namespace osm::nav
