#include "attributecheck.h"
#include <QRegularExpression>
#include <QStringList>
#include <QStringView>
#include <algorithm>
#include <cmath>

namespace osm::qa {
namespace {
QStringView tag(const Way &way, const char *key)
{
    for (const auto &t : way.tags) if (t.key == QLatin1String(key)) return QStringView(t.value).trimmed();
    return {};
}
QStringView baseClass(QStringView value)
{
    if (value.endsWith(QLatin1String("_link"))) value = value.chopped(5);
    return value;
}
const std::array<const char *, 10> classes = {"motorway", "trunk", "primary", "secondary", "tertiary",
                                           "unclassified", "residential", "service", "living_street", "track"};
int classIndex(QStringView highway)
{
    if (highway.isEmpty()) return -1;
    const auto base = baseClass(highway);
    for (int i = 0; i < int(classes.size()); ++i) if (base == QLatin1String(classes[i])) return i;
    return -1;
}
bool yes(QStringView s) { return s == QLatin1String("yes") || s == QLatin1String("true") || s == QLatin1String("1"); }
bool no(QStringView s) { return s == QLatin1String("no") || s == QLatin1String("false") || s == QLatin1String("0"); }
// 1/-1 = fixed direction; 0 = two-way; 2 = conditional/dynamic/unknown.
int direction(const Way &w)
{
    if (!tag(w, "oneway:conditional").isEmpty()) return 2;
    const auto s = tag(w, "oneway");
    if (yes(s)) return 1;
    if (no(s)) return 0;
    if (s == QLatin1String("-1")) return -1;
    if (!s.isEmpty()) return 2;
    return tag(w, "highway") == QLatin1String("motorway") ||
        tag(w, "junction") == QLatin1String("roundabout") ? 1 : 0;
}
const Node *node(const OsmData &data, qint64 id)
{
    const auto it = data.nodes.constFind(id);
    if (it == data.nodes.cend() || !std::isfinite(it->lat) || !std::isfinite(it->lon) ||
        std::abs(it->lat) > 90 || std::abs(it->lon) > 180) return nullptr;
    return &it.value();
}
void locate(AttributeIssue &issue, const Way &w, const OsmData &data)
{
    if (w.nodeIds.isEmpty()) return;
    issue.firstNode = w.nodeIds.first(); issue.lastNode = w.nodeIds.last();
    if (const auto *n = node(data, issue.firstNode)) {
        issue.startValid = true; issue.startLon = n->lon; issue.startLat = n->lat;
        issue.locationValid = true; issue.lon = n->lon; issue.lat = n->lat;
    }
    if (const auto *n = node(data, issue.lastNode)) {
        issue.endValid = true; issue.endLon = n->lon; issue.endLat = n->lat;
        if (!issue.locationValid) { issue.locationValid = true; issue.lon = n->lon; issue.lat = n->lat; }
    }
    if (issue.relatedNode != 0)
        if (const auto *n = node(data, issue.relatedNode)) { issue.locationValid = true; issue.lon = n->lon; issue.lat = n->lat; }
}
double distance(const Node &a, const Node &b)
{
    constexpr double rad = 3.14159265358979323846 / 180.0;
    const double lat = (b.lat - a.lat) * rad;
    const double lon = std::remainder(b.lon - a.lon, 360.0) * rad;
    const double h = std::pow(std::sin(lat / 2), 2) + std::cos(a.lat * rad) * std::cos(b.lat * rad) * std::pow(std::sin(lon / 2), 2);
    return 12742000 * std::asin(std::sqrt(std::clamp(h, 0.0, 1.0)));
}
struct Endpoint {
    std::array<int, 10> votes{};
    int incoming = 0, outgoing = 0, both = 0, unknown = 0, incident = 0;
};
bool nonRoad(const Way &w)
{
    for (const auto *key : {"building", "landuse", "natural", "waterway", "railway", "leisure", "boundary", "power", "barrier", "indoor", "construction", "proposed", "abandoned:highway", "disused:highway"})
        if (!tag(w, key).isEmpty() && tag(w, key) != QLatin1String("no")) return true;
    return yes(tag(w, "area"));
}
}

QString attributeTypeName(AttributeType type)
{
    switch (type) {
    case AttributeType::RoadName: return QStringLiteral("道路名称缺失");
    case AttributeType::RoadClass: return QStringLiteral("道路等级推断");
    case AttributeType::Oneway: return QStringLiteral("单行道标识校验");
    }
    return {};
}
QString attributeSeverityName(AttributeSeverity severity)
{
    switch (severity) {
    case AttributeSeverity::Error: return QStringLiteral("严重");
    case AttributeSeverity::Warning: return QStringLiteral("待核实");
    case AttributeSeverity::Info: return QStringLiteral("提示");
    }
    return {};
}

AttributeReport checkAttributes(const OsmData &data, const AttributeOptions &options,
                                std::function<void(double)> progress, std::atomic_bool *cancel)
{
    AttributeReport report;
    const auto cancelled = [&] {
        if (!cancel || !cancel->load(std::memory_order_relaxed)) return false;
        report.error = QStringLiteral("属性分析已取消"); return true;
    };
    if (cancelled()) return report;
    if (data.summaryOnly) { report.error = QStringLiteral("属性分析需要完整要素数据"); return report; }
    if (options.maxDetailsPerType < 0) { report.error = QStringLiteral("结果明细上限不能为负数"); return report; }
    report.scannedWays = data.ways.size();
    QVector<const Way *> relevant;
    QHash<qint64, Endpoint> endpoints;
    qsizetype scanned = 0;
    for (auto it = data.ways.cbegin(); it != data.ways.cend(); ++it) {
        if (cancelled()) return report;
        const auto &w = it.value();
        const auto highway = tag(w, "highway");
        if (!highway.isEmpty() || (w.nodeIds.size() >= 2 && w.nodeIds.first() != w.nodeIds.last() && !nonRoad(w)))
            relevant.append(&w);
        const int grade = classIndex(highway);
        if (grade >= 0 && w.nodeIds.size() >= 2 && !yes(tag(w, "area"))) {
            const int dir = direction(w);
            for (int end = 0; end < 2; ++end) {
                auto &info = endpoints[end ? w.nodeIds.last() : w.nodeIds.first()];
                ++info.incident; ++info.votes[grade];
                if (dir == 2) ++info.unknown;
                else if (dir == 0) ++info.both;
                else if ((dir == 1 && end == 1) || (dir == -1 && end == 0)) ++info.incoming;
                else ++info.outgoing;
            }
        }
        if (progress && ((++scanned & 1023) == 0)) progress(.3 * double(scanned) / std::max<qsizetype>(1, data.ways.size()));
    }
    if (cancelled()) return report;
    std::sort(relevant.begin(), relevant.end(), [](const Way *a, const Way *b) { return a->id < b->id; });
    const auto append = [&](int type, AttributeIssue issue, const Way &w) {
        ++report.counts[type];
        if (report.details[type].size() >= options.maxDetailsPerType) { report.truncated[type] = true; return; }
        locate(issue, w, data); report.details[type].append(std::move(issue));
    };
    const QRegularExpression national(QStringLiteral("^G[0-9]+"), QRegularExpression::CaseInsensitiveOption);
    const QRegularExpression provincial(QStringLiteral("^S[0-9]+"), QRegularExpression::CaseInsensitiveOption);
    const QRegularExpression street(QStringLiteral("(路|街|巷|大道|\\b(street|road|avenue|lane|drive)\\b)"), QRegularExpression::CaseInsensitiveOption);
    const QRegularExpression languageName(QStringLiteral("^name:[a-z]{2,3}(?:[-_][A-Za-z0-9]+)*$"));
    for (qsizetype i = 0; i < relevant.size(); ++i) {
        if (cancelled()) return report;
        const auto &w = *relevant[i];
        const auto highway = tag(w, "highway"); const int grade = classIndex(highway);
        if (!highway.isEmpty()) ++report.roadWays;
        if ((grade >= 0 || highway == QLatin1String("road")) && !yes(tag(w, "area"))) {
            ++report.nameChecked;
            if (tag(w, "name").isEmpty() && tag(w, "ref").isEmpty() && !yes(tag(w, "noname"))) {
                QString translated;
                for (const auto &t : w.tags)
                    if (t.key.startsWith(QLatin1String("name:")) && languageName.match(t.key).hasMatch() &&
                        !t.value.trimmed().isEmpty()) { translated = t.value.trimmed(); break; }
                AttributeIssue issue; issue.current = highway.toString();
                issue.code = translated.isEmpty() ? QStringLiteral("missing_name") : QStringLiteral("language_only_name");
                issue.severity = translated.isEmpty() && grade >= 0 && grade <= 2 ? AttributeSeverity::Error :
                    translated.isEmpty() ? AttributeSeverity::Warning : AttributeSeverity::Info;
                issue.wayId = w.id;
                issue.suggestion = translated.isEmpty() ? QStringLiteral("核实名称/编号；确实无名时标注 noname=yes") : QStringLiteral("核实是否补全 name=%1").arg(translated);
                issue.reason = translated.isEmpty() ? QStringLiteral("可通车道路缺少 name、ref 和多语言名称，且未声明 noname=yes") : QStringLiteral("仅有多语言名称，主名称 name 未填写；未要求道路必须同时有中英文名");
                append(0, std::move(issue), w);
            }
        }
        if ((highway.isEmpty() || highway == QLatin1String("road")) && w.nodeIds.size() >= 2 && !nonRoad(w) && w.nodeIds.first() != w.nodeIds.last()) {
            const auto name = tag(w, "name"); const auto ref = tag(w, "ref");
            std::array<int, 10> votes{}; QStringList reasons; int sources = 0, connectedEnds = 0;
            for (qint64 id : {w.nodeIds.first(), w.nodeIds.last()}) {
                const auto endpoint = endpoints.constFind(id);
                if (endpoint == endpoints.cend()) continue;
                ++connectedEnds;
                for (int c = 0; c < int(classes.size()); ++c) votes[c] += 2 * std::min(2, endpoint->votes[c]);
            }
            if (connectedEnds) { ++sources; reasons << QStringLiteral("%1 个端点连接已分类道路").arg(connectedEnds); }
            const bool fastName = name.contains(QStringLiteral("高速")) || name.contains(QLatin1String("expressway"), Qt::CaseInsensitive) || name.contains(QLatin1String("motorway"), Qt::CaseInsensitive);
            const bool nationalName = name.contains(QStringLiteral("国道")) || national.match(ref.toString()).hasMatch();
            const bool provinceName = name.contains(QStringLiteral("省道")) || provincial.match(ref.toString()).hasMatch();
            const bool streetName = street.match(name.toString()).hasMatch();
            if (fastName || nationalName || provinceName || streetName) {
                const int candidate = fastName ? 0 : nationalName ? 2 : provinceName ? 3 : 6;
                votes[candidate] += fastName || nationalName || provinceName ? 8 : 2;
                ++sources; reasons << QStringLiteral("名称/编号模式指向 %1（名称不是法定道路等级依据）").arg(QLatin1String(classes[candidate]));
            }
            const bool roadEvidence = fastName || nationalName || provinceName || streetName || connectedEnds == 2 || highway == QLatin1String("road") ||
                yes(tag(w, "motor_vehicle")) || tag(w, "motor_vehicle") == QLatin1String("designated") || yes(tag(w, "motorcar"));
            if (roadEvidence) {
                bool complete = true; double length = 0; const Node *previous = nullptr;
                for (auto id : w.nodeIds) {
                    if (cancelled()) return report;
                    const auto *n = node(data, id);
                    if (!n) { complete = false; previous = nullptr; continue; }
                    if (previous) length += distance(*previous, *n);
                    previous = n;
                }
                double sinuosity = 0;
                const auto *first = node(data, w.nodeIds.first()); const auto *last = node(data, w.nodeIds.last());
                if (complete && first && last && distance(*first, *last) > .1) sinuosity = length / distance(*first, *last);
                if (complete && length > 0) {
                    ++sources;
                    if (length < 120) ++votes[7];
                    else if (length > 800 && sinuosity < 1.2) ++votes[5];
                    reasons << QStringLiteral("长度 %1 m，曲折度 %2；几何仅作弱证据").arg(length, 0, 'f', 0).arg(sinuosity, 0, 'f', 2);
                } else reasons << QStringLiteral("节点缺失/坐标无效，无法完整计算几何");
                int best = 0, total = 0, runner = 0;
                for (int c = 0; c < int(classes.size()); ++c) { total += votes[c]; if (votes[c] > votes[best]) best = c; }
                for (int c = 0; c < int(classes.size()); ++c) if (c != best) runner = std::max(runner, votes[c]);
                AttributeIssue issue; issue.wayId = w.id; issue.code = QStringLiteral("class_suggestion"); issue.current = highway.isEmpty() ? QStringLiteral("缺少 highway") : highway.toString();
                issue.severity = AttributeSeverity::Info;
                issue.suggestion = total ? QString::fromLatin1(classes[best]) : QStringLiteral("证据不足，需人工分类");
                issue.confidence = total ? std::min(.95, .3 + .4 * votes[best] / total + .07 * std::min(sources, 3)) : 0;
                if (runner == votes[best] || !complete) issue.confidence = std::min(issue.confidence, .5);
                if (sources == 1) issue.confidence = std::min(issue.confidence, .5);
                if (runner == votes[best] && total) reasons << QStringLiteral("候选等级得分相同，证据存在分歧");
                reasons << QStringLiteral("启发式参考评分，不是统计概率；仅提供建议，未写回数据");
                issue.reason = reasons.join(QStringLiteral("；")); append(1, std::move(issue), w);
            }
        }
        if (!highway.isEmpty()) {
            ++report.onewayChecked;
            const auto value = tag(w, "oneway"); const auto junction = tag(w, "junction");
            QStringList problems, suggestions;
            AttributeIssue issue; issue.wayId = w.id; issue.code = QStringLiteral("oneway_review");
            issue.current = value.isEmpty() ? QStringLiteral("未显式填写（按道路默认值）") : value.toString();
            const bool valid = value.isEmpty() || yes(value) || no(value) || value == QLatin1String("-1") || value == QLatin1String("reversible") || value == QLatin1String("alternating");
            if (!valid) { problems << QStringLiteral("oneway 值不合法：%1").arg(value.toString()); suggestions << QStringLiteral("使用 yes/no/-1/reversible/alternating 等规范值"); issue.severity = AttributeSeverity::Error; }
            if (tag(w, "oneway:conditional").isEmpty()) {
                if (junction == QLatin1String("roundabout") && no(value)) {
                    problems << QStringLiteral("junction=roundabout 与显式双向 oneway=no 不一致"); suggestions << QStringLiteral("核实环岛类型与通行方向");
                } else if (highway == QLatin1String("motorway") && no(value)) {
                    problems << QStringLiteral("高速道路显式标为双向，需核实是否为特殊路段"); suggestions << QStringLiteral("人工核实，不能仅凭 motorway 自动覆盖显式 no");
                }
                const int dir = direction(w);
                if (valid && grade >= 0 && (dir == 1 || dir == -1) && w.nodeIds.size() >= 2 && w.nodeIds.first() != w.nodeIds.last()) {
                    for (auto id : {w.nodeIds.first(), w.nodeIds.last()}) {
                        const auto it = endpoints.constFind(id);
                        if (it != endpoints.cend() && it->incident >= 2 && it->both == 0 && it->unknown == 0 &&
                            (it->incoming == 0 || it->outgoing == 0)) {
                            issue.relatedNode = id;
                            problems << QStringLiteral("节点 %1 的相邻单行道路方向全部%2，缺少反向衔接（可能为裁剪或数据不完整）").arg(id).arg(it->incoming == 0 ? QStringLiteral("向外") : QStringLiteral("向内"));
                            suggestions << QStringLiteral("核实节点 %1 附近的单行方向；-1 表示沿节点序列反向").arg(id);
                        }
                    }
                }
            }
            if (!problems.isEmpty()) { issue.reason = problems.join(QStringLiteral("；")); issue.suggestion = suggestions.join(QStringLiteral("；")); append(2, std::move(issue), w); }
        }
        if (progress && ((i & 255) == 0)) progress(.3 + .7 * double(i) / std::max<qsizetype>(1, relevant.size()));
    }
    if (cancelled()) return report;
    if (progress) progress(1);
    return report;
}
}
