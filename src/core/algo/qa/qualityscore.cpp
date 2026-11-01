#include "qualityscore.h"
#include <QHash>
#include <QStringList>
#include <algorithm>
#include <cmath>

namespace osm::qa {
double QualityMetric::score() const
{
    return checked > 0 ? 100.0 * (1.0 - double(std::clamp(failed, qint64(0), checked)) / checked) : 0;
}

QualityReport scoreQuality(const OsmData &data, const TopologyReport &topology,
                           const AttributeReport &attributes, const QualityOptions &options,
                           std::atomic_bool *cancel, std::function<void(double)> progress)
{
    QualityReport out;
    out.evaluatedAt = options.evaluatedAt.toUTC();
    out.freshnessHalfLifeDays = options.freshnessHalfLifeDays;
    out.weights = options.weights;
    const QString names[] = {QStringLiteral("完整性"), QStringLiteral("准确性"),
                             QStringLiteral("一致性"), QStringLiteral("时效性")};
    for (int i = 0; i < 4; ++i) out.dimensions[i].name = names[i];
    const auto fail = [&](const QString &error) { out.error = error; return out; };
    const auto cancelled = [&] { return cancel && cancel->load(std::memory_order_relaxed); };
    if (cancelled()) return fail(QStringLiteral("质量评分已取消"));
    if (data.summaryOnly) return fail(QStringLiteral("质量评分需要完整要素数据"));
    if (!topology.ok() || !attributes.ok()) return fail(QStringLiteral("质量评分需要已完成的拓扑和属性检查"));
    if (!options.evaluatedAt.isValid() || !std::isfinite(options.freshnessHalfLifeDays) || options.freshnessHalfLifeDays <= 0)
        return fail(QStringLiteral("评分时间或时效半衰期无效"));
    double weightSum = 0;
    for (double weight : options.weights) {
        if (!std::isfinite(weight) || weight <= 0) return fail(QStringLiteral("四维权重必须为有限正数"));
        weightSum += weight;
    }
    if (!std::isfinite(weightSum)) return fail(QStringLiteral("四维权重总和无效"));
    out.elementCount = qint64(data.nodes.size()) + data.ways.size() + data.relations.size();
    if (!out.elementCount) return fail(QStringLiteral("空数据无法评分"));
    if (topology.scannedNodes != data.nodes.size() || topology.scannedWays != data.ways.size()
        || topology.scannedRelations != data.relations.size() || attributes.scannedWays != data.ways.size())
        return fail(QStringLiteral("检测报告与当前数据规模不一致，请重新检查"));

    QualityMetric refs{QStringLiteral("节点/成员引用完整率")};
    QualityMetric coords{QStringLiteral("坐标合法率")};
    QualityMetric shapes{QStringLiteral("路径节点序列有效率")};
    QualityMetric segments{QStringLiteral("已知坐标线段有效率")};
    QualityMetric tags{QStringLiteral("标签自洽率")};
    double freshness = 0;
    qint64 visited = 0, steps = 0;
    const auto tick = [&] {
        if ((++steps & 1023) == 0) {
            if (progress) progress(double(visited) / out.elementCount);
            return !cancelled();
        }
        return true;
    };
    const auto inspect = [&](const auto &element) {
        ++visited;
        if (!element.tags.isEmpty()) {
            ++tags.checked;
            bool bad = false;
            QHash<QString, QString> values;
            for (const auto &tag : element.tags) {
                if (!tick()) return false;
                const QString key = tag.key.trimmed(), value = tag.value.trimmed();
                if (key.isEmpty() || value.isEmpty() || (values.contains(key) && values.value(key) != value)) bad = true;
                values.insert(key, value);
            }
            const QString direction = values.value(QStringLiteral("oneway")).toLower();
            if (!direction.isEmpty()) {
                static const QStringList allowed{QStringLiteral("yes"), QStringLiteral("no"), QStringLiteral("1"),
                    QStringLiteral("0"), QStringLiteral("true"), QStringLiteral("false"), QStringLiteral("-1"),
                    QStringLiteral("reversible"), QStringLiteral("alternating")};
                if (!allowed.contains(direction)) bad = true;
                const bool twoWay = direction == QLatin1String("no") || direction == QLatin1String("0") || direction == QLatin1String("false");
                if (twoWay && values.value(QStringLiteral("junction")) == QLatin1String("roundabout")
                    && !values.contains(QStringLiteral("oneway:conditional"))) bad = true;
            }
            if (bad) ++tags.failed;
        }
        if (element.timestampMs != kUnknownTimestamp) {
            ++out.timestampCount;
            const double ageMs = double(out.evaluatedAt.toMSecsSinceEpoch()) - double(element.timestampMs);
            if (ageMs < 0) ++out.futureTimestampCount;
            else freshness += 100.0 * std::exp2(-ageMs / 86400000.0 / options.freshnessHalfLifeDays);
        }
        return tick();
    };
    const auto validCoordinate = [](const Node &node) {
        return std::isfinite(node.lat) && std::isfinite(node.lon) && node.lat >= -90
            && node.lat <= 90 && node.lon >= -180 && node.lon <= 180;
    };
    for (const auto &node : data.nodes) {
        if (!inspect(node)) return fail(QStringLiteral("质量评分已取消"));
        ++coords.checked;
        if (!validCoordinate(node))
            ++coords.failed;
    }
    for (const auto &way : data.ways) {
        if (!inspect(way)) return fail(QStringLiteral("质量评分已取消"));
        ++shapes.checked;
        bool distinct = false;
        auto previous = data.nodes.constEnd();
        for (qint64 id : way.nodeIds) {
            if (!tick()) return fail(QStringLiteral("质量评分已取消"));
            ++refs.checked;
            if (!data.nodes.contains(id)) ++refs.failed;
            if (id != way.nodeIds.first()) distinct = true;
            const auto current = data.nodes.constFind(id);
            if (previous != data.nodes.constEnd() && current != data.nodes.constEnd()
                && validCoordinate(*previous) && validCoordinate(*current)) {
                ++segments.checked;
                // Equal coordinates, including equivalent +/-180 meridians and poles,
                // produce a zero-length segment even when node IDs differ.
                if (previous->lat == current->lat && (previous->lon == current->lon
                    || std::abs(previous->lon - current->lon) == 360 || std::abs(current->lat) == 90))
                    ++segments.failed;
            }
            previous = current;
        }
        if (!distinct) ++shapes.failed;
    }
    for (const auto &relation : data.relations) {
        if (!inspect(relation)) return fail(QStringLiteral("质量评分已取消"));
        for (const auto &member : relation.members) {
            if (!tick()) return fail(QStringLiteral("质量评分已取消"));
            ++refs.checked;
            bool exists = false;
            switch (member.type) {
            case RelationMember::Type::Node: exists = data.nodes.contains(member.ref); break;
            case RelationMember::Type::Way: exists = data.ways.contains(member.ref); break;
            case RelationMember::Type::Relation: exists = data.relations.contains(member.ref); break;
            }
            if (!exists) ++refs.failed;
        }
    }
    out.dimensions[0].metrics = {refs, {QStringLiteral("道路名称完整率"), attributes.nameChecked, attributes.counts[0]}};
    out.dimensions[1].metrics = {coords, shapes, segments};
    out.dimensions[2].metrics = {tags,
        {QStringLiteral("路径连通规则通过率"), topology.scannedWays, topology.danglingConfirmedCount},
        {QStringLiteral("节点唯一率"), topology.scannedNodes, qMax<qint64>(0, topology.duplicateNodeCount - topology.duplicateGroupCount)}};
    for (int i = 0; i < 3; ++i) {
        auto &dimension = out.dimensions[i];
        int available = 0;
        for (const auto &metric : dimension.metrics) if (metric.checked > 0) {
            dimension.score += metric.score(); ++available;
        }
        dimension.available = available > 0;
        if (available) dimension.score /= available;
    }
    auto &time = out.dimensions[3];
    time.available = out.timestampCount > 0;
    if (time.available) time.score = freshness / out.timestampCount;
    double usedWeight = 0;
    for (int i = 0; i < 4; ++i) if (out.dimensions[i].available) {
        ++out.availableDimensions;
        usedWeight += options.weights[i];
    }
    if (usedWeight > 0) for (int i = 0; i < 4; ++i) if (out.dimensions[i].available)
        out.total += out.dimensions[i].score * (options.weights[i] / usedWeight);
    out.total = std::clamp(out.total, 0.0, 100.0);
    if (cancelled()) return fail(QStringLiteral("质量评分已取消"));
    if (progress) progress(1);
    return out;
}
} // namespace osm::qa
