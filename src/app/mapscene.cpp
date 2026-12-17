#include "mapscene.h"

#ifdef OSM_WB_HAVE_GEOS
#include "data/geometry/Geometry.h"
#include <QDataStream>
#include <QIODevice>
#endif

#include <QHash>
#include <QSet>
#include <QPolygonF>
#include <QStringView>
#include <algorithm>
#include <cmath>
#include <QThread>
#include <future>
#include <limits>
#include <optional>
#include <vector>
#include <chrono>

namespace app {
namespace {
QStringView tag(const QVector<osm::Tag> &tags, const char *key)
{
    for (const auto &t : tags)
        if (t.key == QLatin1String(key))
            return QStringView(t.value);
    return {};
}

MapFeature::Style style(const QVector<osm::Tag> &tags)
{
    const auto highway = tag(tags, "highway");
    if (!highway.isEmpty()) {
        if (highway == QLatin1String("motorway") || highway == QLatin1String("trunk")
            || highway == QLatin1String("primary") || highway == QLatin1String("secondary")
            || highway.endsWith(QLatin1String("_link")))
            return MapFeature::MajorRoad;
        return MapFeature::Road;
    }
    if (!tag(tags, "building").isEmpty() && tag(tags, "building") != QLatin1String("no"))
        return MapFeature::Building;
    if (tag(tags, "natural") == QLatin1String("water") || !tag(tags, "water").isEmpty()
        || tag(tags, "waterway") == QLatin1String("riverbank"))
        return MapFeature::Water;
    if (!tag(tags, "waterway").isEmpty())
        return MapFeature::Waterway;
    if (!tag(tags, "railway").isEmpty())
        return MapFeature::Railway;
    if (!tag(tags, "landuse").isEmpty() || !tag(tags, "leisure").isEmpty()
        || tag(tags, "natural") == QLatin1String("wood")
        || tag(tags, "natural") == QLatin1String("scrub")
        || tag(tags, "natural") == QLatin1String("grassland"))
        return MapFeature::Land;
    return MapFeature::Generic;
}

bool isAreaWay(const osm::Way &way, MapFeature::Style featureStyle)
{
    const bool closed = way.nodeIds.size() >= 4 && way.nodeIds.first() == way.nodeIds.last();
    return closed && tag(way.tags, "area") != QLatin1String("no")
        && (featureStyle == MapFeature::Land || featureStyle == MapFeature::Water
            || featureStyle == MapFeature::Building || tag(way.tags, "area") == QLatin1String("yes"));
}

bool coordinate(const osm::OsmData &data, qint64 id, QPointF &point,
                const MapPointMapper &mapPoint)
{
    const auto it = data.nodes.constFind(id);
    if (it == data.nodes.cend() || !std::isfinite(it->lon) || !std::isfinite(it->lat))
        return false;
    // 有映射时数据里可能是 EPSG:3857 的米制值，不能再按经纬度范围筛
    if (!mapPoint && (std::abs(it->lat) > 90 || std::abs(it->lon) > 180))
        return false;
    point = mapPoint ? mapPoint(it->lon, it->lat) : QPointF(it->lon, it->lat);
    return true;
}

bool appendLine(QPainterPath &path, const QVector<qint64> &ids,
                const osm::OsmData &data, bool ring, const MapPointMapper &mapPoint)
{
    if (ring && (ids.size() < 4 || ids.first() != ids.last())) return false;
    QPolygonF part; part.reserve(ids.size());
    for (qint64 id : ids) {
        QPointF point;
        if (!coordinate(data, id, point, mapPoint)) {
            if (ring) return false;
            if (!part.isEmpty()) { path.addPolygon(part); part.clear(); }
            continue;
        }
        part.append(point);
    }
    if (!part.isEmpty()) path.addPolygon(part);
    if (ring) path.closeSubpath();
    return path.elementCount() > 1;
}

// Assemble split/reversed member ways into rings, independently for outer/inner.
QPainterPath rings(const QVector<const osm::Way *> &ways, const osm::OsmData &data,
                   std::atomic_bool *cancel, const MapPointMapper &mapPoint,
                   bool *complete = nullptr)
{
    QMultiHash<qint64, int> endpoints;
    for (int i = 0; i < ways.size(); ++i) {
        if (ways[i]->nodeIds.size() < 2) {
            if (complete)
                *complete = false;
            continue;
        }
        endpoints.insert(ways[i]->nodeIds.first(), i);
        endpoints.insert(ways[i]->nodeIds.last(), i);
    }
    QSet<int> used;
    QPainterPath result;
    result.setFillRule(Qt::OddEvenFill);
    for (int i = 0; i < ways.size(); ++i) {
        if (cancel && cancel->load(std::memory_order_relaxed))
            return {};
        if (used.contains(i) || ways[i]->nodeIds.size() < 2)
            continue;
        used.insert(i);
        auto ids = ways[i]->nodeIds;
        while (ids.first() != ids.last()) {
            int next = -1;
            const auto candidates = endpoints.values(ids.last());
            for (int candidate : candidates)
                if (!used.contains(candidate) && (next < 0 || candidate < next))
                    next = candidate;
            if (next < 0)
                break;
            used.insert(next);
            const auto &part = ways[next]->nodeIds;
            if (part.first() == ids.last()) {
                for (qsizetype j = 1; j < part.size(); ++j)
                    ids.append(part[j]);
            } else {
                for (qsizetype j = part.size() - 2; j >= 0; --j)
                    ids.append(part[j]);
            }
        }
        const bool closed = ids.size() >= 4 && ids.first() == ids.last();
        if (complete) {
            QPainterPath ring;
            if (!closed || !appendLine(ring, ids, data, true, mapPoint))
                *complete = false;
            else
                result.addPath(ring);
        } else {
            appendLine(result, ids, data, true, mapPoint);
        }
    }
    return result;
}

struct SurfaceRing {
    QPolygonF coordinates;
    QPainterPath outline;
    double twiceArea = 0;
};

SurfaceRing surfaceRing(const QPolygonF &coordinates)
{
    SurfaceRing ring;
    if (coordinates.size() < 4 || coordinates.first() != coordinates.last())
        return ring;
    const auto origin = coordinates.first();
    for (qsizetype i = 1; i < coordinates.size(); ++i) {
        const auto a = coordinates.at(i - 1) - origin;
        const auto b = coordinates.at(i) - origin;
        ring.twiceArea += a.x() * b.y() - b.x() * a.y();
    }
    ring.twiceArea = std::abs(ring.twiceArea);
    if (ring.twiceArea > 0) {
        ring.coordinates = coordinates;
        ring.outline.addPolygon(coordinates);
        ring.outline.closeSubpath();
    }
    return ring;
}

#ifdef OSM_WB_HAVE_GEOS
bool validSurfaces(const QVector<SurfaceRing> &shells, const QVector<QVector<SurfaceRing>> &holes,
                   const std::atomic_bool *cancel)
{
    QByteArray wkb;
    QDataStream stream(&wkb, QIODevice::WriteOnly);
    stream.setByteOrder(QDataStream::LittleEndian);
    const auto writeRing = [&](const SurfaceRing &ring) {
        stream << quint32(ring.coordinates.size());
        for (const auto &point : ring.coordinates)
            stream << point.x() << point.y();
    };
    stream << quint8(1) << quint32(6) << quint32(shells.size()); // OGC MultiPolygon
    for (qsizetype i = 0; i < shells.size(); ++i) {
        if (cancel && cancel->load(std::memory_order_relaxed))
            return false;
        stream << quint8(1) << quint32(3) << quint32(1 + holes.at(i).size());
        writeRing(shells.at(i));
        for (const auto &hole : holes.at(i))
            writeRing(hole);
    }
    return stream.status() == QDataStream::Ok && core::Geometry::fromWkb(wkb).isValid();
}
#else
bool disjointInteriors(QVector<QPainterPath> areas, const std::atomic_bool *cancel)
{
    std::sort(areas.begin(), areas.end(), [](const QPainterPath &a, const QPainterPath &b) {
        return a.boundingRect().left() < b.boundingRect().left();
    });
    for (qsizetype i = 0; i < areas.size(); ++i) {
        if (cancel && cancel->load(std::memory_order_relaxed))
            return false;
        const auto bounds = areas.at(i).boundingRect();
        for (qsizetype j = i + 1; j < areas.size(); ++j) {
            const auto next = areas.at(j).boundingRect();
            if (next.left() >= bounds.right())
                break;
            if (bounds.intersects(next) && !areas.at(i).intersected(areas.at(j)).isEmpty())
                return false;
        }
    }
    return true;
}

bool validSurfaces(const QVector<SurfaceRing> &shells, const QVector<QVector<SurfaceRing>> &holes,
                   const std::atomic_bool *cancel)
{
    QVector<QPainterPath> areas;
    for (qsizetype i = 0; i < shells.size(); ++i) {
        QVector<QPainterPath> interiors;
        auto area = shells.at(i).outline;
        for (const auto &hole : holes.at(i)) {
            interiors.append(hole.outline);
            area.addPath(hole.outline);
        }
        if (!disjointInteriors(std::move(interiors), cancel))
            return false;
        areas.append(std::move(area));
    }
    return disjointInteriors(std::move(areas), cancel);
}
#endif

bool validSurface(const QPainterPath &outer, const QPainterPath &inner, const std::atomic_bool *cancel)
{
    QVector<SurfaceRing> shells;
    for (const auto &polygon : outer.toSubpathPolygons()) {
        auto shell = surfaceRing(polygon);
        if (shell.coordinates.isEmpty())
            return false;
        shells.append(std::move(shell));
    }
    if (shells.isEmpty())
        return false;

    QVector<QVector<SurfaceRing>> holes(shells.size());
    for (const auto &polygon : inner.toSubpathPolygons()) {
        if (cancel && cancel->load(std::memory_order_relaxed))
            return false;
        auto hole = surfaceRing(polygon);
        if (hole.coordinates.isEmpty())
            return false;
        const auto bounds = hole.outline.boundingRect();
        auto smallest = std::numeric_limits<double>::infinity();
        qsizetype owner = -1;
        for (qsizetype i = 0; i < shells.size(); ++i) {
            const auto &shell = shells.at(i);
            if (shell.twiceArea < smallest && shell.outline.boundingRect().contains(bounds)
                && shell.outline.contains(hole.outline)) {
                smallest = shell.twiceArea;
                owner = i;
            }
        }
        if (owner < 0)
            return false;
        holes[owner].append(std::move(hole));
    }
    return validSurfaces(shells, holes, cancel);
}

} // namespace

MapObjectGeometry mapObjectGeometry(const osm::OsmData &data, osm::RelationMember::Type type,
                                    qint64 id, std::atomic_bool *cancel)
{
    MapObjectGeometry result;
    const auto includeNode = [&](qint64 ref) {
        QPointF point;
        if (!coordinate(data, ref, point, {})) {
            result.complete = false;
            return;
        }
        auto &bounds = result.bounds;
        if (!bounds.valid) {
            bounds = {true, point.y(), point.x(), point.y(), point.x()};
            return;
        }
        bounds.minLat = std::min(bounds.minLat, point.y());
        bounds.minLon = std::min(bounds.minLon, point.x());
        bounds.maxLat = std::max(bounds.maxLat, point.y());
        bounds.maxLon = std::max(bounds.maxLon, point.x());
    };
    const auto includeWay = [&](const osm::Way &way) {
        if (way.nodeIds.size() < 2)
            result.complete = false;
        for (qint64 ref : way.nodeIds)
            includeNode(ref);
    };

    using Type = osm::RelationMember::Type;
    if (type == Type::Node) {
        includeNode(id);
    } else if (type == Type::Way) {
        const auto it = data.ways.constFind(id);
        if (it == data.ways.cend()) {
            result.complete = false;
            return result;
        }
        includeWay(it.value());
        result.area = result.complete && isAreaWay(it.value(), style(it->tags));
        appendLine(result.path, it->nodeIds, data, result.area, {});
        if (result.area && !validSurface(result.path, {}, cancel)) {
            result.area = false;
            result.complete = false;
        }
    } else {
        const auto it = data.relations.constFind(id);
        if (it == data.relations.cend()) {
            result.complete = false;
            return result;
        }
        const auto typeTag = tag(it->tags, "type");
        const bool polygon = typeTag == QLatin1String("multipolygon") || typeTag == QLatin1String("boundary");
        QVector<const osm::Way *> ways, outer, inner;
        for (const auto &member : it->members) {
            if (cancel && cancel->load(std::memory_order_relaxed))
                return {};
            if (member.type == Type::Node) {
                includeNode(member.ref);
            } else if (member.type == Type::Way) {
                const auto way = data.ways.constFind(member.ref);
                if (way == data.ways.cend()) {
                    result.complete = false;
                    continue;
                }
                includeWay(way.value());
                ways.append(&way.value());
                if (member.role == QLatin1String("inner"))
                    inner.append(&way.value());
                else if (member.role == QLatin1String("outer") || member.role.isEmpty())
                    outer.append(&way.value());
            } else {
                // Nested members are compared structurally; this view resolves
                // only direct members and never follows a relation cycle.
                result.complete = false;
            }
        }
        if (polygon && result.complete) {
            auto shells = rings(outer, data, cancel, {}, &result.complete);
            const auto holes = rings(inner, data, cancel, {}, &result.complete);
            result.area = result.complete && validSurface(shells, holes, cancel);
            if (result.area) {
                shells.addPath(holes);
                shells.setFillRule(Qt::OddEvenFill);
                result.path = std::move(shells);
            } else {
                result.complete = false;
            }
        }
        if (!result.area) {
            result.path = {};
            for (const auto *way : ways)
                appendLine(result.path, way->nodeIds, data, false, {});
        }
    }
    return result;
}

std::shared_ptr<const MapScene> buildMapScene(const osm::OsmData &data, std::atomic_bool *cancel,
                                             std::function<void(double)> progress, int maxWorkers,
                                             const MapPointMapper &mapPoint)
{
    auto scene = std::make_shared<MapScene>();
    auto cancelled = [&] { return cancel && cancel->load(std::memory_order_relaxed); };
    scene->points.reserve(data.nodes.size());
    scene->pointIds.reserve(data.nodes.size());
    scene->features.reserve(data.ways.size() + data.relations.size());
    const auto countTags = [&](const QVector<osm::Tag> &tags) {
        for (const auto &tag : tags) ++scene->tagKeyCounts[tag.key];
    };
    qsizetype completed = 0;
    // Use actual node extent to fit the file even when its declared bounds are broad.
    for (const auto &node : data.nodes) {
        if (cancelled())
            return {};
        countTags(node.tags);
        if (progress && ((++completed & 65535) == 0)) progress(.2 * double(completed) / std::max<qsizetype>(1, data.nodes.size()));
        if (!std::isfinite(node.lon) || !std::isfinite(node.lat)) continue;
        if (!mapPoint && (std::abs(node.lat) > 90 || std::abs(node.lon) > 180)) continue;
        const QPointF point = mapPoint ? mapPoint(node.lon, node.lat) : QPointF(node.lon, node.lat);
        if (!node.tags.isEmpty()) scene->pointTags.insert(int(scene->points.size()), node.tags);
        scene->pointIds.append(node.id);
        scene->points.append(point);
        auto &b = scene->bounds;
        if (!b.valid)
            b = {true, point.y(), point.x(), point.y(), point.x()};
        else {
            b.minLat = std::min(b.minLat, point.y());
            b.maxLat = std::max(b.maxLat, point.y());
            b.minLon = std::min(b.minLon, point.x());
            b.maxLon = std::max(b.maxLon, point.x());
        }
    }
    if (progress) progress(.2);
    completed = 0;
    QSet<qint64> areaMembers;
    for (const auto &relation : data.relations) {
        if (cancelled())
            return {};
        countTags(relation.tags);
        if (progress && ((++completed & 255) == 0)) progress(.2 + .15 * double(completed) / std::max<qsizetype>(1, data.relations.size()));
        if (tag(relation.tags, "type") != QLatin1String("multipolygon"))
            continue;
        QVector<const osm::Way *> outer, inner;
        for (const auto &member : relation.members) {
            if (member.type != osm::RelationMember::Type::Way)
                continue;
            const auto it = data.ways.constFind(member.ref);
            if (it == data.ways.cend())
                continue;
            if (member.role == QLatin1String("inner"))
                inner.append(&it.value());
            else if (member.role.isEmpty() || member.role == QLatin1String("outer"))
                outer.append(&it.value());
        }
        MapFeature feature;
        feature.id = relation.id;
        feature.tags = relation.tags;
        feature.referenceCount = relation.members.size();
        feature.path = rings(outer, data, cancel, mapPoint);
        if (feature.path.isEmpty())
            continue;
        feature.path.addPath(rings(inner, data, cancel, mapPoint));
        feature.path.setFillRule(Qt::OddEvenFill);
        feature.bounds = feature.path.boundingRect();
        feature.style = style(relation.tags);
        feature.area = true;
        feature.layer = 2;
        scene->features.append(std::move(feature));
        for (const auto *way : outer)
            areaMembers.insert(way->id);
        for (const auto *way : inner)
            areaMembers.insert(way->id);
    }
    if (progress) progress(.35);
    QVector<const osm::Way *> ways; ways.reserve(data.ways.size());
    for (auto it = data.ways.cbegin(); it != data.ways.cend(); ++it) ways.append(&it.value());
    const auto makeFeature = [&](const osm::Way &way) -> std::optional<MapFeature> {
        MapFeature feature;
        feature.id = way.id; feature.tags = way.tags; feature.referenceCount = way.nodeIds.size();
        feature.style = style(way.tags);
        feature.area = isAreaWay(way, feature.style);
        if (feature.area && areaMembers.contains(way.id)) return {};
        if (!appendLine(feature.path, way.nodeIds, data, feature.area, mapPoint)) return {};
        feature.bounds = feature.path.boundingRect();
        return feature;
    };
    struct Part { QVector<MapFeature> features; QHash<QString, qint64> tags; };
    std::atomic<qsizetype> processed{0};
    const auto buildPart = [&](qsizetype begin, qsizetype end) {
        Part part; part.features.reserve(end - begin); qsizetype pending = 0;
        const auto *input = ways.constData();
        for (qsizetype i = begin; i < end && !cancelled(); ++i) {
            const auto &way = *input[i];
            for (const auto &tag : way.tags) ++part.tags[tag.key];
            if (auto feature = makeFeature(way)) part.features.append(std::move(*feature));
            if (++pending == 256) { processed.fetch_add(pending, std::memory_order_relaxed); pending = 0; }
        }
        processed.fetch_add(pending, std::memory_order_relaxed);
        return part;
    };
    const auto consume = [&](Part part) {
        for (auto it = part.tags.cbegin(); it != part.tags.cend(); ++it) scene->tagKeyCounts[it.key()] += it.value();
        for (auto &feature : part.features) scene->features.append(std::move(feature));
    };
    int workers = ways.size() < 10000 ? 1 : std::clamp(maxWorkers > 0 ? maxWorkers : QThread::idealThreadCount(), 1, 4);
    if (workers == 1) {
        // Bound each serial batch too, so progress/cancellation stay responsive.
        for (qsizetype start = 0; start < ways.size(); start += 4096) {
            consume(buildPart(start, std::min(start + 4096, ways.size())));
            if (progress) progress(.35 + .4 * double(processed.load()) / std::max<qsizetype>(1, ways.size()));
            if (cancelled()) return {};
        }
    } else {
        std::vector<std::future<Part>> futures;
        for (int i = 0; i < workers; ++i) {
            const auto start = ways.size() * i / workers, end = ways.size() * (i + 1) / workers;
            futures.push_back(std::async(std::launch::async, buildPart, start, end));
        }
        for (auto &future : futures) {
            while (future.wait_for(std::chrono::milliseconds(60)) != std::future_status::ready)
                if (progress) progress(.35 + .4 * double(processed.load()) / std::max<qsizetype>(1, ways.size()));
            // Consume in input order, preserving deterministic painter order.
            consume(future.get());
        }
    }
    if (cancelled())
        return {};
    if (progress) progress(.75);
    // Sort compact ordinals instead of repeatedly moving millions of paths.
    // Bucket by painter order; only filled areas need sorting by area size.
    std::array<QVector<int>, 16> groups;
    QVector<double> areas; areas.reserve(scene->features.size());
    const auto *features = scene->features.constData();
    for (int i = 0; i < scene->features.size(); ++i) {
        const auto &f = features[i];
        groups[(f.area ? 0 : 8) + int(f.style)].append(i);
        areas.append(f.bounds.width() * f.bounds.height());
    }
    const auto *sizes = areas.constData();
    for (int i = 0; i < 8; ++i) {
        if (cancelled()) return {};
        std::stable_sort(groups[i].begin(), groups[i].end(), [sizes](int a, int b) { return sizes[a] > sizes[b]; });
    }
    QVector<MapFeature> ordered; ordered.reserve(scene->features.size());
    auto *originals = scene->features.data();
    for (const auto &group : groups)
        for (int index : group) ordered.append(std::move(originals[index]));
    scene->features = std::move(ordered);
    if (progress) progress(.8);
    if (!prepareMapScene(*scene, cancel, [progress](double p) { if (progress) progress(.8 + .2 * p); })) return {};
    return scene;
}
} // namespace app
