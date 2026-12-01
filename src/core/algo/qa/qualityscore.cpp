#include "qualityscore.h"
#include "qualityevidence.h"
#include <QHash>
#include <QStringList>
#include <algorithm>
#include <cmath>

namespace osm::qa {
QString qualityProfileName(QualityProfile profile)
{
    switch (profile) {
    case QualityProfile::General: return QStringLiteral("通用检查");
    case QualityProfile::Roads: return QStringLiteral("道路命名采集");
    case QualityProfile::Buildings: return QStringLiteral("建筑地址采集");
    case QualityProfile::Poi: return QStringLiteral("POI 名称采集");
    }
    return {};
}
QualityOptions qualityPreset(QualityProfile profile)
{
    QualityOptions options; options.profile = profile;
    if (profile == QualityProfile::Roads) options.requiredTagGroups = {QStringLiteral("name|ref")};
    if (profile == QualityProfile::Buildings) options.requiredTagGroups = {QStringLiteral("addr:housenumber"), QStringLiteral("addr:street|addr:place")};
    if (profile == QualityProfile::Poi) options.requiredTagGroups = {QStringLiteral("name")};
    return options;
}
QString validateQualityOptions(const QualityOptions &options)
{
    if (qualityProfileName(options.profile).isEmpty()) return QStringLiteral("未知评分方案");
    if (options.roadToleranceMeters != 0 && (!std::isfinite(options.roadToleranceMeters)
        || options.roadToleranceMeters < 2 || options.roadToleranceMeters > 100))
        return QStringLiteral("道路匹配容差应在 2–100 米之间");
    if (!options.evaluatedAt.isValid() || !std::isfinite(options.freshnessHalfLifeDays) || options.freshnessHalfLifeDays <= 0)
        return QStringLiteral("评分时间或时效半衰期无效");
    if (!std::isfinite(options.recentDays) || !std::isfinite(options.staleDays)
        || options.recentDays <= 0 || options.staleDays <= options.recentDays)
        return QStringLiteral("时效分段必须满足 0 < 近期天数 < 陈旧天数");
    double sum = 0;
    for (double weight : options.weights) {
        if (!std::isfinite(weight) || weight <= 0) return QStringLiteral("四维权重必须为有限正数");
        sum += weight;
    }
    if (!std::isfinite(sum)) return QStringLiteral("四维权重总和无效");
    if (options.profile == QualityProfile::General && !options.requiredTagGroups.isEmpty())
        return QStringLiteral("自定义属性规则需要选择道路、建筑或 POI 方案");
    if (options.requiredTagGroups.size() > 32) return QStringLiteral("属性规则最多 32 组");
    for (const auto &group : options.requiredTagGroups) {
        const auto keys = group.split(QLatin1Char('|'));
        if (keys.size() > 32) return QStringLiteral("每组属性最多 32 个候选键");
        for (const auto &key : keys) if (key.trimmed().isEmpty() || key.size() > 255 || key.contains(QLatin1Char(';')))
            return QStringLiteral("属性规则包含空键、分号或超长键");
    }
    return {};
}
double QualityReport::availableWeightPercent() const
{
    double sum = 0, available = 0;
    for (int i = 0; i < 4; ++i) { sum += weights[i]; if (dimensions[i].available) available += weights[i]; }
    return ok() && sum > 0 ? 100.0 * (available / sum) : 0;
}
bool comparableQualityReports(const QualityReport &a, const QualityReport &b)
{
    return a.ok() && b.ok() && a.profile == b.profile && a.requiredTagGroups == b.requiredTagGroups
        && a.weights == b.weights && a.freshnessHalfLifeDays == b.freshnessHalfLifeDays
        && a.recentDays == b.recentDays && a.staleDays == b.staleDays && a.evaluatedAt == b.evaluatedAt
        && a.evidenceFile == b.evidenceFile
        && a.referenceAccuracy == b.referenceAccuracy
        && a.externalEvidence.value("fingerprint") == b.externalEvidence.value("fingerprint");
}
bool comparableQualityTotals(const QualityReport &a, const QualityReport &b)
{
    if (!comparableQualityReports(a, b)) return false;
    for (int i = 0; i < 4; ++i)
        if (a.dimensions[i].available != b.dimensions[i].available) return false;
    return (a.timestampCount == 0 && b.timestampCount == 0)
        || (a.timestampCount == a.elementCount && b.timestampCount == b.elementCount);
}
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
    out.profile = options.profile;
    out.requiredTagGroups = options.requiredTagGroups;
    out.recentDays = options.recentDays; out.staleDays = options.staleDays;
    out.evidenceFile = options.evidenceFile;
    out.evidenceNotes = {QStringLiteral("四维总分中的准确性为规则检查；外部道路参照比较独立展示，真实位置与属性真实性未全面核验。"),
        QStringLiteral("完整性覆盖文件内部引用和选定属性；现实地物遗漏率未评估。"),
        QStringLiteral("OSM 修改时间不等同于实地核验时间；缺失引用的边界归因需要额外提供提取证据。"),
        QStringLiteral("业务属性方案不裁剪输入；准确性、一致性与时效性仍评价全部输入要素。")};
    const QString names[] = {QStringLiteral("完整性"), QStringLiteral("准确性"),
                             QStringLiteral("一致性"), QStringLiteral("时效性")};
    for (int i = 0; i < 4; ++i) out.dimensions[i].name = names[i];
    const auto fail = [&](const QString &error) { out.error = error; return out; };
    const auto cancelled = [&] { return cancel && cancel->load(std::memory_order_relaxed); };
    if (cancelled()) return fail(QStringLiteral("质量评分已取消"));
    if (data.summaryOnly) return fail(QStringLiteral("质量评分需要完整要素数据"));
    if (!topology.ok() || !attributes.ok()) return fail(QStringLiteral("质量评分需要已完成的拓扑和属性检查"));
    const auto optionsError = validateQualityOptions(options);
    if (!optionsError.isEmpty()) return fail(optionsError);
    out.elementCount = qint64(data.nodes.size()) + data.ways.size() + data.relations.size();
    if (!out.elementCount) return fail(QStringLiteral("空数据无法评分"));
    if (topology.scannedNodes != data.nodes.size() || topology.scannedWays != data.ways.size()
        || topology.scannedRelations != data.relations.size() || attributes.scannedWays != data.ways.size())
        return fail(QStringLiteral("检测报告与当前数据规模不一致，请重新检查"));

    QualityMetric refs{QStringLiteral("节点/成员引用完整率")};
    out.referenceChecks = {{{QStringLiteral("way"), QStringLiteral("node")},
        {QStringLiteral("relation"), QStringLiteral("node")},
        {QStringLiteral("relation"), QStringLiteral("way")},
        {QStringLiteral("relation"), QStringLiteral("relation")}}};
    const auto reference = [&](int category, qint64 parent, qint64 target, bool exists) {
        auto &check = out.referenceChecks[category];
        ++refs.checked; ++check.checked;
        if (!exists) {
            ++refs.failed; ++check.missing;
            // Stable smallest (parent ID, target ID) occurrences across QHash seeds.
            // Diagnostic examples are deliberately bounded, not a random sample.
            const std::array<qint64, 2> sample{{parent, target}};
            const auto pos = std::lower_bound(check.missingSamples.begin(), check.missingSamples.end(), sample);
            if (check.missingSamples.size() < 20 || pos != check.missingSamples.end()) {
                check.missingSamples.insert(pos, sample);
                if (check.missingSamples.size() > 20) check.missingSamples.removeLast();
            }
        }
    };
    QualityMetric coords{QStringLiteral("坐标合法率")};
    QualityMetric shapes{QStringLiteral("路径节点序列有效率")};
    QualityMetric segments{QStringLiteral("已知坐标线段有效率")};
    QualityMetric tags{QStringLiteral("标签自洽率")};
    QVector<QualityMetric> required;
    QVector<QStringList> alternatives;
    for (const auto &group : options.requiredTagGroups) {
        auto keys = group.split(QLatin1Char('|'));
        for (auto &key : keys) key = key.trimmed();
        alternatives.append(keys);
        required.append({QStringLiteral("业务属性完整率：%1").arg(group)});
    }
    double freshness = 0;
    qint64 visited = 0, steps = 0;
    const auto tick = [&] {
        if ((++steps & 1023) == 0) {
            if (progress) progress(double(visited) / out.elementCount);
            return !cancelled();
        }
        return true;
    };
    const auto inspect = [&](const auto &element, bool isWay = false) {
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
            const auto present = [&](const QString &key) {
                const auto value = values.value(key); return !value.isEmpty() && value != QLatin1String("no");
            };
            bool target = false;
            switch (options.profile) {
            case QualityProfile::General: break;
            case QualityProfile::Roads: target = isWay && present(QStringLiteral("highway")); break;
            case QualityProfile::Buildings: target = present(QStringLiteral("building")); break;
            case QualityProfile::Poi: target = present(QStringLiteral("amenity")) || present(QStringLiteral("shop"))
                || present(QStringLiteral("tourism")) || present(QStringLiteral("leisure")) || present(QStringLiteral("office")); break;
            }
            if (target) {
                ++out.profileElementCount;
                for (int i = 0; i < required.size(); ++i) {
                    ++required[i].checked;
                    bool found = false;
                    for (const auto &key : alternatives[i]) found |= !values.value(key).isEmpty();
                    // An explicitly unnamed road is exempt from the naming requirement.
                    if (options.profile == QualityProfile::Roads && alternatives[i].contains(QStringLiteral("name"))
                        && values.value(QStringLiteral("noname")) == QLatin1String("yes")) found = true;
                    if (!found) ++required[i].failed;
                }
            }
        }
        if (element.timestampMs != kUnknownTimestamp) {
            ++out.timestampCount;
            const double ageMs = double(out.evaluatedAt.toMSecsSinceEpoch()) - double(element.timestampMs);
            if (ageMs < 0) { ++out.futureTimestampCount; ++out.ageBuckets[3]; }
            else {
                const double days = ageMs / 86400000.0;
                ++out.ageBuckets[days <= options.recentDays ? 0 : days <= options.staleDays ? 1 : 2];
                freshness += 100.0 * std::exp2(-days / options.freshnessHalfLifeDays);
            }
        } else ++out.ageBuckets[4];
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
        if (!inspect(way, true)) return fail(QStringLiteral("质量评分已取消"));
        ++shapes.checked;
        bool distinct = false;
        auto previous = data.nodes.constEnd();
        for (qint64 id : way.nodeIds) {
            if (!tick()) return fail(QStringLiteral("质量评分已取消"));
            const auto current = data.nodes.constFind(id);
            reference(0, way.id, id, current != data.nodes.constEnd());
            if (id != way.nodeIds.first()) distinct = true;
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
            bool exists = false;
            int category = 0;
            switch (member.type) {
            case RelationMember::Type::Node: category = 1; exists = data.nodes.contains(member.ref); break;
            case RelationMember::Type::Way: category = 2; exists = data.ways.contains(member.ref); break;
            case RelationMember::Type::Relation: category = 3; exists = data.relations.contains(member.ref); break;
            }
            reference(category, relation.id, member.ref, exists);
        }
    }
    out.dimensions[0].metrics = {refs};
    out.evidenceNotes.append(QStringLiteral("缺失引用按出现次数分类：道路→节点 %1；关系→节点 %2；关系→道路 %3；关系→关系 %4。"
        "分类及对象 ID 样例用于追查，不直接证明缺失原因；JSON 报告每类最多保留 20 条样例。")
        .arg(out.referenceChecks[0].missing).arg(out.referenceChecks[1].missing)
        .arg(out.referenceChecks[2].missing).arg(out.referenceChecks[3].missing));
    if (options.profile != QualityProfile::General && (out.profileElementCount == 0 || required.isEmpty()))
        out.evidenceNotes.append(QStringLiteral("业务属性方案无适用对象或未配置必需属性，相关属性未评估。"));
    if (options.profile == QualityProfile::General)
        out.dimensions[0].metrics.append({QStringLiteral("道路名称完整率"), attributes.nameChecked, attributes.counts[0]});
    else out.dimensions[0].metrics += required;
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
    out.intrinsicAccuracy = out.dimensions[1];
    if (!options.evidenceFile.isEmpty()) {
        QString evidenceError;
        out.externalEvidence = evaluateQualityEvidence(data, options.evidenceFile, cancel, &evidenceError,
                                                       options.roadRegion, options.roadToleranceMeters);
        if (!evidenceError.isEmpty()) return fail(evidenceError);
        const auto road = out.externalEvidence.value("roadComparison").toObject();
        out.referenceAccuracy = road.value("scoreAccuracyRequested").toBool();
        if (out.referenceAccuracy) {
            auto &accuracy = out.dimensions[1];
            accuracy = {QStringLiteral("准确性（道路参照符合率）")};
            const auto score = road.value("osmAgreementPercent");
            accuracy.available = score.isDouble();
            if (accuracy.available) accuracy.score = score.toDouble();
            out.evidenceNotes[0] = QStringLiteral("准确性已采用道路外部参照符合率：匹配的 OSM 道路长度 / 可评估 OSM 道路长度 × 100%。"
                "这是相对于所给参照、道路类型和容差的几何符合程度，不是实测真值准确率；无可评估道路时记 N/A，不回退成规则高分。");
            out.evidenceNotes[3] = QStringLiteral("完整性、一致性和时效性评价整份输入；准确性仅覆盖声明区域内筛选出的道路，"
                "因此总分为范围受限的参考总分，不能代表全要素真实准确率。");
            out.evidenceNotes.append(QStringLiteral("原坐标与路径规则检查已独立保留，不与参照符合率混合平均。来源独立性、比例尺、日期及坐标转换限制见外部证据。"));
        } else {
            out.evidenceNotes.append(QStringLiteral("外部参照为独立的局部补充评价，不改变整份文件的规则总分；来源独立性和快照时间为用户声明。"));
        }
    }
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
