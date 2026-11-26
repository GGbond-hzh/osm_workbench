// ============================================================================
// io/format/navdata.cpp —— 从 OsmData 生成标准化导航数据
// 所属：src/core/io/format（osm_core 静态库）
// 说明：抽取规则集中在这里，NavWriter 不重新解释 OSM 标签，避免「导出端」与
//       「写入端」各有一套过滤条件。所有枚举和字符串都按确定性顺序输出。
// ============================================================================

#include "io/format/navdata.h"

#include "io/format/navformat.h"

#include <QDateTime>
#include <QRegularExpression>
#include <QSet>

#include <algorithm>
#include <cmath>

namespace osm::nav {

namespace {

QString tagValue(const QVector<Tag> &tags, const QString &key)
{
    for (const Tag &tag : tags) {
        if (tag.key == key)
            return tag.value.trimmed();
    }
    return {};
}

bool tagIsPresentAndNotNo(const QVector<Tag> &tags, const QString &key)
{
    const QString value = tagValue(tags, key);
    return !value.isEmpty() && value.compare(QStringLiteral("no"), Qt::CaseInsensitive) != 0;
}

QString firstNonEmpty(const QVector<Tag> &tags, const QStringList &keys)
{
    for (const QString &key : keys) {
        const QString value = tagValue(tags, key);
        if (!value.isEmpty())
            return value;
    }
    return {};
}

NavRoadClass classifyRoad(const QString &highway)
{
    if (highway == QLatin1String("motorway") || highway == QLatin1String("motorway_link"))
        return NavRoadClass::Motorway;
    if (highway == QLatin1String("trunk") || highway == QLatin1String("trunk_link"))
        return NavRoadClass::Trunk;
    if (highway == QLatin1String("primary") || highway == QLatin1String("primary_link"))
        return NavRoadClass::Primary;
    if (highway == QLatin1String("secondary") || highway == QLatin1String("secondary_link"))
        return NavRoadClass::Secondary;
    if (highway == QLatin1String("tertiary") || highway == QLatin1String("tertiary_link"))
        return NavRoadClass::Tertiary;
    if (highway == QLatin1String("residential") || highway == QLatin1String("unclassified"))
        return NavRoadClass::Residential;
    if (highway == QLatin1String("service"))
        return NavRoadClass::Service;
    if (highway == QLatin1String("living_street"))
        return NavRoadClass::LivingStreet;
    if (highway == QLatin1String("cycleway"))
        return NavRoadClass::Cycleway;
    if (highway == QLatin1String("footway") || highway == QLatin1String("steps"))
        return NavRoadClass::Footway;
    if (highway == QLatin1String("pedestrian"))
        return NavRoadClass::Pedestrian;
    if (highway == QLatin1String("path") || highway == QLatin1String("bridleway"))
        return NavRoadClass::Path;
    if (highway == QLatin1String("track"))
        return NavRoadClass::Track;
    return NavRoadClass::Other;
}

NavRoadDirection classifyDirection(const QVector<Tag> &tags)
{
    const QString oneway = tagValue(tags, QStringLiteral("oneway")).toLower();
    if (oneway == QLatin1String("-1") || oneway == QLatin1String("reverse"))
        return NavRoadDirection::Backward;
    if (oneway == QLatin1String("yes") || oneway == QLatin1String("true")
        || oneway == QLatin1String("1")) {
        return NavRoadDirection::Forward;
    }
    if (oneway == QLatin1String("no") || oneway == QLatin1String("false")
        || oneway == QLatin1String("0")) {
        return NavRoadDirection::TwoWay;
    }
    // 环岛按 OSM 常用约定视为顺 node 顺序单行；显式 oneway=no 已在上面先行返回。
    if (tagValue(tags, QStringLiteral("junction")).compare(
            QStringLiteral("roundabout"), Qt::CaseInsensitive) == 0) {
        return NavRoadDirection::Forward;
    }
    return NavRoadDirection::TwoWay;
}

quint16 parseSpeedLimitKph(const QVector<Tag> &tags)
{
    const QString raw = tagValue(tags, QStringLiteral("maxspeed"));
    if (raw.isEmpty())
        return 0;
    static const QRegularExpression numberPattern(QStringLiteral("(\\d+(?:\\.\\d+)?)"));
    const QRegularExpressionMatch match = numberPattern.match(raw);
    if (!match.hasMatch())
        return 0;
    bool ok = false;
    double value = match.captured(1).toDouble(&ok);
    if (!ok || !std::isfinite(value) || value <= 0.0)
        return 0;
    const QString lower = raw.toLower();
    if (lower.contains(QLatin1String("mph")))
        value *= 1.609344;
    else if (lower.contains(QLatin1String("kn")) || lower.contains(QLatin1String("knot")))
        value *= 1.852;
    const qint64 rounded = qRound64(value);
    return quint16(std::clamp<qint64>(rounded, 0, 65535));
}

quint16 classifyRoadFlags(const QVector<Tag> &tags)
{
    quint16 flags = 0;
    if (tagIsPresentAndNotNo(tags, QStringLiteral("bridge")))
        flags |= kRoadFlagBridge;
    if (tagIsPresentAndNotNo(tags, QStringLiteral("tunnel")))
        flags |= kRoadFlagTunnel;
    if (tagValue(tags, QStringLiteral("junction")).compare(
            QStringLiteral("roundabout"), Qt::CaseInsensitive) == 0) {
        flags |= kRoadFlagRoundabout;
    }
    return flags;
}

struct PoiCategoryRule {
    const char *key;
    NavPoiCategory category;
};

constexpr PoiCategoryRule kPoiCategoryRules[] = {
    {"amenity", NavPoiCategory::Amenity},
    {"shop", NavPoiCategory::Shop},
    {"tourism", NavPoiCategory::Tourism},
    {"leisure", NavPoiCategory::Leisure},
    {"office", NavPoiCategory::Office},
    {"healthcare", NavPoiCategory::Healthcare},
    {"historic", NavPoiCategory::Historic},
    {"public_transport", NavPoiCategory::PublicTransport},
    {"railway", NavPoiCategory::PublicTransport},
};

bool classifyPoi(const QVector<Tag> &tags, NavPoiCategory *category, QString *value)
{
    for (const PoiCategoryRule &rule : kPoiCategoryRules) {
        const QString v = tagValue(tags, QString::fromLatin1(rule.key));
        if (!v.isEmpty() && v.compare(QStringLiteral("no"), Qt::CaseInsensitive) != 0) {
            *category = rule.category;
            *value = v;
            return true;
        }
    }
    const QString highway = tagValue(tags, QStringLiteral("highway")).toLower();
    if (highway == QLatin1String("bus_stop") || highway == QLatin1String("rest_area")
        || highway == QLatin1String("services")) {
        *category = highway == QLatin1String("bus_stop")
            ? NavPoiCategory::PublicTransport : NavPoiCategory::Other;
        *value = highway;
        return true;
    }
    return false;
}

QString poiAddress(const QVector<Tag> &tags)
{
    const QString full = tagValue(tags, QStringLiteral("addr:full"));
    if (!full.isEmpty())
        return full;

    QStringList parts;
    const QStringList keys{
        QStringLiteral("addr:province"),
        QStringLiteral("addr:city"),
        QStringLiteral("addr:district"),
        QStringLiteral("addr:street"),
        QStringLiteral("addr:housenumber"),
    };
    for (const QString &key : keys) {
        const QString part = tagValue(tags, key);
        if (!part.isEmpty() && !parts.contains(part))
            parts.append(part);
    }
    return parts.join(QStringLiteral(", "));
}

QString roadName(const QVector<Tag> &tags)
{
    return firstNonEmpty(tags, {QStringLiteral("name"), QStringLiteral("name:zh"),
                                QStringLiteral("name:en"), QStringLiteral("int_name"),
                                QStringLiteral("ref")});
}

QString poiName(const QVector<Tag> &tags)
{
    return firstNonEmpty(tags, {QStringLiteral("name"), QStringLiteral("name:zh"),
                                QStringLiteral("name:en"), QStringLiteral("int_name")});
}

bool validCoordinate(double lon, double lat)
{
    return std::isfinite(lon) && std::isfinite(lat)
        && lon >= -180.0 && lon <= 180.0 && lat >= -90.0 && lat <= 90.0;
}

void extendBounds(NavBounds &bounds, double lon, double lat)
{
    if (!bounds.valid) {
        bounds.valid = true;
        bounds.minLon = bounds.maxLon = lon;
        bounds.minLat = bounds.maxLat = lat;
        return;
    }
    bounds.minLon = std::min(bounds.minLon, lon);
    bounds.maxLon = std::max(bounds.maxLon, lon);
    bounds.minLat = std::min(bounds.minLat, lat);
    bounds.maxLat = std::max(bounds.maxLat, lat);
}

bool fail(QString *error, const QString &message)
{
    if (error)
        *error = message;
    return false;
}

} // namespace

const NavIdIndexEntry *NavIndex::findRoad(qint64 sourceWayId) const
{
    const auto it = roadsById.constFind(sourceWayId);
    return it == roadsById.constEnd() ? nullptr : &it.value();
}

const NavIdIndexEntry *NavIndex::findPoi(qint64 sourceNodeId) const
{
    const auto it = poisById.constFind(sourceNodeId);
    return it == poisById.constEnd() ? nullptr : &it.value();
}

QVector<NavNameRef> NavIndex::refsForName(const QString &name) const
{
    return names.value(normalizeNavName(name));
}

QString roadClassName(NavRoadClass value)
{
    switch (value) {
    case NavRoadClass::Unknown: return QStringLiteral("unknown");
    case NavRoadClass::Motorway: return QStringLiteral("motorway");
    case NavRoadClass::Trunk: return QStringLiteral("trunk");
    case NavRoadClass::Primary: return QStringLiteral("primary");
    case NavRoadClass::Secondary: return QStringLiteral("secondary");
    case NavRoadClass::Tertiary: return QStringLiteral("tertiary");
    case NavRoadClass::Residential: return QStringLiteral("residential");
    case NavRoadClass::Service: return QStringLiteral("service");
    case NavRoadClass::LivingStreet: return QStringLiteral("living_street");
    case NavRoadClass::Cycleway: return QStringLiteral("cycleway");
    case NavRoadClass::Footway: return QStringLiteral("footway");
    case NavRoadClass::Pedestrian: return QStringLiteral("pedestrian");
    case NavRoadClass::Path: return QStringLiteral("path");
    case NavRoadClass::Track: return QStringLiteral("track");
    case NavRoadClass::Other: return QStringLiteral("other");
    }
    return QStringLiteral("unknown");
}

QString poiCategoryName(NavPoiCategory value)
{
    switch (value) {
    case NavPoiCategory::Unknown: return QStringLiteral("unknown");
    case NavPoiCategory::Amenity: return QStringLiteral("amenity");
    case NavPoiCategory::Shop: return QStringLiteral("shop");
    case NavPoiCategory::Tourism: return QStringLiteral("tourism");
    case NavPoiCategory::Leisure: return QStringLiteral("leisure");
    case NavPoiCategory::Office: return QStringLiteral("office");
    case NavPoiCategory::Healthcare: return QStringLiteral("healthcare");
    case NavPoiCategory::Historic: return QStringLiteral("historic");
    case NavPoiCategory::PublicTransport: return QStringLiteral("public_transport");
    case NavPoiCategory::Other: return QStringLiteral("other");
    }
    return QStringLiteral("unknown");
}

QString directionName(NavRoadDirection value)
{
    switch (value) {
    case NavRoadDirection::TwoWay: return QStringLiteral("two_way");
    case NavRoadDirection::Forward: return QStringLiteral("forward");
    case NavRoadDirection::Backward: return QStringLiteral("backward");
    }
    return QStringLiteral("two_way");
}

QString normalizeNavName(const QString &name)
{
    return name.simplified().toCaseFolded();
}

bool buildNavDataset(const OsmData &source, NavDataset &out,
                     NavBuildReport *report, QString *error,
                     const NavBuildOptions &options)
{
    if (source.summaryOnly)
        return fail(error, QStringLiteral("导航格式需要完整节点坐标，不能从 summaryOnly 数据构建"));

    NavBuildReport localReport;
    localReport.scannedNodes = source.nodes.size();
    localReport.scannedWays = source.ways.size();

    NavDataset result;
    result.roads.reserve(source.ways.size());
    result.pois.reserve(source.nodes.size() / 10);

    QVector<qint64> wayIds;
    wayIds.reserve(source.ways.size());
    for (auto it = source.ways.cbegin(); it != source.ways.cend(); ++it)
        wayIds.append(it.key());
    std::sort(wayIds.begin(), wayIds.end());

    for (qint64 wayId : wayIds) {
        const Way &way = source.ways.value(wayId);
        const QString highway = tagValue(way.tags, QStringLiteral("highway"));
        if (highway.isEmpty()) {
            ++localReport.skippedRoadWithoutHighway;
            continue;
        }
        ++localReport.roadCandidates;
        if (tagValue(way.tags, QStringLiteral("area")).compare(
                QStringLiteral("yes"), Qt::CaseInsensitive) == 0) {
            ++localReport.skippedRoadArea;
            continue;
        }

        QVector<qint64> refs;
        refs.reserve(way.nodeIds.size());
        for (qint64 nodeId : way.nodeIds) {
            if (refs.isEmpty() || refs.last() != nodeId)
                refs.append(nodeId);
        }
        if (refs.size() < 2) {
            ++localReport.skippedRoadTooShort;
            continue;
        }

        NavRoad road;
        road.sourceWayId = way.id;
        road.name = roadName(way.tags);
        road.ref = tagValue(way.tags, QStringLiteral("ref"));
        road.highway = highway;
        road.roadClass = classifyRoad(highway);
        road.direction = classifyDirection(way.tags);
        road.speedLimitKph = parseSpeedLimitKph(way.tags);
        road.flags = classifyRoadFlags(way.tags);
        road.timestampMs = way.timestampMs;
        road.points.reserve(refs.size());

        bool missing = false;
        for (qint64 nodeId : refs) {
            const auto nodeIt = source.nodes.constFind(nodeId);
            if (nodeIt == source.nodes.cend() || !validCoordinate(nodeIt->lon, nodeIt->lat)) {
                missing = true;
                break;
            }
            road.points.append({nodeId, nodeIt->lon, nodeIt->lat});
        }
        if (missing) {
            ++localReport.skippedRoadMissingNode;
            continue;
        }
        if (road.points.size() < 2) {
            ++localReport.skippedRoadTooShort;
            continue;
        }
        result.roads.append(std::move(road));
        ++localReport.emittedRoads;
    }

    QVector<qint64> nodeIds;
    nodeIds.reserve(source.nodes.size());
    for (auto it = source.nodes.cbegin(); it != source.nodes.cend(); ++it)
        nodeIds.append(it.key());
    std::sort(nodeIds.begin(), nodeIds.end());

    for (qint64 nodeId : nodeIds) {
        const Node &node = source.nodes.value(nodeId);
        NavPoiCategory category = NavPoiCategory::Unknown;
        QString categoryValue;
        if (!classifyPoi(node.tags, &category, &categoryValue))
            continue;
        if (!validCoordinate(node.lon, node.lat)) {
            ++localReport.skippedInvalidPoiCoordinate;
            continue;
        }
        NavPoi poi;
        poi.sourceNodeId = node.id;
        poi.name = poiName(node.tags);
        poi.category = category;
        poi.categoryValue = categoryValue;
        poi.address = poiAddress(node.tags);
        poi.lon = node.lon;
        poi.lat = node.lat;
        poi.timestampMs = node.timestampMs;
        result.pois.append(std::move(poi));
        ++localReport.emittedPois;
    }

    std::sort(result.roads.begin(), result.roads.end(),
              [](const NavRoad &a, const NavRoad &b) {
                  return a.sourceWayId < b.sourceWayId;
              });
    std::sort(result.pois.begin(), result.pois.end(),
              [](const NavPoi &a, const NavPoi &b) {
                  return a.sourceNodeId < b.sourceNodeId;
              });

    result.info.version = 1;
    result.info.flags = kHeaderFlagCanonicalOrder;
    result.info.createdAtMs = options.createdAtMs >= 0
        ? options.createdAtMs : QDateTime::currentMSecsSinceEpoch();
    result.info.sourceFile = source.sourceFile;
    result.info.generator = options.generator;
    result.info.crsEpsg = 4326;
    result.info.axisOrder = 0;
    result.info.projection = 0;
    result.info.roadCount = quint64(result.roads.size());
    result.info.poiCount = quint64(result.pois.size());
    result.info.metadata.insert(QStringLiteral("extractor"),
                                QStringLiteral("osm_to_navigation_v1"));

    if (source.bounds.valid) {
        result.info.bounds = {true, source.bounds.minLat, source.bounds.minLon,
                              source.bounds.maxLat, source.bounds.maxLon};
    } else {
        for (const NavRoad &road : result.roads)
            for (const NavPoint &point : road.points)
                extendBounds(result.info.bounds, point.lon, point.lat);
        for (const NavPoi &poi : result.pois)
            extendBounds(result.info.bounds, poi.lon, poi.lat);
    }
    if (result.info.bounds.valid)
        result.info.flags |= kHeaderFlagBoundsValid;

    out = std::move(result);
    if (report)
        *report = localReport;
    if (error)
        error->clear();
    return true;
}

} // namespace osm::nav
