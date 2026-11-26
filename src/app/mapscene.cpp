#include "mapscene.h"

#include <QHash>
#include <QSet>
#include <QPolygonF>
#include <QStringView>
#include <algorithm>
#include <cmath>
#include <QThread>
#include <future>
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

} // namespace

MapFeature::Style styleForTags(const QVector<osm::Tag> &tags)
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

namespace {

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
                   std::atomic_bool *cancel, const MapPointMapper &mapPoint)
{
    QMultiHash<qint64, int> endpoints;
    for (int i = 0; i < ways.size(); ++i) {
        if (ways[i]->nodeIds.size() < 2)
            continue;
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
        appendLine(result, ids, data, true, mapPoint);
    }
    return result;
}
} // namespace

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
        feature.style = styleForTags(relation.tags);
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
        feature.style = styleForTags(way.tags);
        const bool closed = way.nodeIds.size() >= 4 && way.nodeIds.first() == way.nodeIds.last();
        feature.area = closed && tag(way.tags, "area") != QLatin1String("no")
            && (feature.style == MapFeature::Land || feature.style == MapFeature::Water
                || feature.style == MapFeature::Building || tag(way.tags, "area") == QLatin1String("yes"));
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
