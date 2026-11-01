// ============================================================================
// xmlparser.cpp —— XmlOsmParser 实现：XML 状态机与进度/取消/错误定位
// 所属：src/core/parser（osm_core 静态库）
//
// 作用：流式解析 <bounds>/<node>/<way>/<relation>/<tag>/<nd>/<member>，
//       逐元素写入 OsmData；非法或缺失属性时给出带行列号的错误信息。
// 思路：readNext() 循环 + Context 状态机；进度用 characterOffset()/文件大小
//       计算（增量 ≥0.1% 才回调，避免刷爆事件循环），因字符数与字节数不等，
//       结束时显式补报 1.0；每轮循环检查 atomic 取消标志。
// 调用：经工厂创建后被三处调用方使用；错误信息最终展示在 GUI 日志/CLI 终端。
// ============================================================================

#include "io/parser/xmlparser.h"
#include "data/osm/osmdata.h"

#include <QXmlStreamReader>
#include <QDateTime>

namespace osm {

static QString formatError(const QXmlStreamReader &xml)
{
    return QStringLiteral("第 %1 行第 %2 列: %3")
        .arg(xml.lineNumber())
        .arg(xml.columnNumber())
        .arg(xml.errorString());
}

bool XmlOsmParser::parse(QIODevice &in, OsmData &out, QString *error,
                         std::function<void(double)> progress, std::atomic_bool *cancel)
{
    out.clear();
    QXmlStreamReader xml(&in);
    const qint64 total = in.size();

    enum class Context { None, Node, Way, Relation };
    Context ctx = Context::None;
    Node node;
    Way way;
    Relation relation;
    double lastReported = -1.0;

    while (!xml.atEnd()) {
        if (cancel && cancel->load(std::memory_order_relaxed)) {
            if (error)
                *error = QStringLiteral("解析已取消");
            return false;
        }

        xml.readNext();
        if (xml.hasError()) {
            if (error)
                *error = formatError(xml);
            return false;
        }

        if (progress && total > 0) {
            const qint64 offset = xml.characterOffset();
            if (offset >= 0) {
                const double p = double(offset) / double(total);
                if (p - lastReported >= 0.001 || p >= 1.0) {
                    lastReported = p;
                    progress(p);
                }
            }
        }

        if (xml.tokenType() == QXmlStreamReader::StartElement) {
            const auto name = xml.name();
            const auto attrs = xml.attributes();
            const auto timestamp = [&] {
                const auto value = attrs.value(QLatin1String("timestamp"));
                const auto date = QDateTime::fromString(value.toString(), Qt::ISODateWithMs);
                // A timezone-free value depends on the reader's machine timezone.
                return date.isValid() && date.timeSpec() != Qt::LocalTime
                    ? date.toMSecsSinceEpoch() : kUnknownTimestamp;
            };
            if (name == QLatin1String("bounds")) {
                out.bounds.valid = true;
                out.bounds.minLat = attrs.value(QLatin1String("minlat")).toDouble();
                out.bounds.minLon = attrs.value(QLatin1String("minlon")).toDouble();
                out.bounds.maxLat = attrs.value(QLatin1String("maxlat")).toDouble();
                out.bounds.maxLon = attrs.value(QLatin1String("maxlon")).toDouble();
            } else if (name == QLatin1String("node")) {
                ctx = Context::Node;
                node = Node{};
                node.timestampMs = timestamp();
                bool okId = false, okLat = false, okLon = false;
                node.id = attrs.value(QLatin1String("id")).toLongLong(&okId);
                node.lat = attrs.value(QLatin1String("lat")).toDouble(&okLat);
                node.lon = attrs.value(QLatin1String("lon")).toDouble(&okLon);
                if (!okId || !okLat || !okLon) {
                    if (error)
                        *error = formatError(xml) + QStringLiteral(": node 缺少有效的 id/lat/lon");
                    return false;
                }
            } else if (name == QLatin1String("way")) {
                ctx = Context::Way;
                way = Way{};
                way.timestampMs = timestamp();
                bool okId = false;
                way.id = attrs.value(QLatin1String("id")).toLongLong(&okId);
                if (!okId) {
                    if (error)
                        *error = formatError(xml) + QStringLiteral(": way 缺少有效的 id");
                    return false;
                }
            } else if (name == QLatin1String("relation")) {
                ctx = Context::Relation;
                relation = Relation{};
                relation.timestampMs = timestamp();
                bool okId = false;
                relation.id = attrs.value(QLatin1String("id")).toLongLong(&okId);
                if (!okId) {
                    if (error)
                        *error = formatError(xml) + QStringLiteral(": relation 缺少有效的 id");
                    return false;
                }
            } else if (name == QLatin1String("tag")) {
                const Tag tag{attrs.value(QLatin1String("k")).toString(),
                              attrs.value(QLatin1String("v")).toString()};
                switch (ctx) {
                case Context::Node: node.tags.append(tag); break;
                case Context::Way: way.tags.append(tag); break;
                case Context::Relation: relation.tags.append(tag); break;
                case Context::None: break;
                }
            } else if (name == QLatin1String("nd")) {
                if (ctx == Context::Way) {
                    bool ok = false;
                    const qint64 ref = attrs.value(QLatin1String("ref")).toLongLong(&ok);
                    if (!ok) {
                        if (error)
                            *error = formatError(xml) + QStringLiteral(": nd 缺少有效的 ref");
                        return false;
                    }
                    way.nodeIds.append(ref);
                }
            } else if (name == QLatin1String("member")) {
                if (ctx == Context::Relation) {
                    RelationMember m;
                    const auto typeStr = attrs.value(QLatin1String("type"));
                    if (typeStr == QLatin1String("node"))
                        m.type = RelationMember::Type::Node;
                    else if (typeStr == QLatin1String("way"))
                        m.type = RelationMember::Type::Way;
                    else if (typeStr == QLatin1String("relation"))
                        m.type = RelationMember::Type::Relation;
                    else {
                        if (error)
                            *error = formatError(xml) + QStringLiteral(": member 类型无效");
                        return false;
                    }
                    bool ok = false;
                    m.ref = attrs.value(QLatin1String("ref")).toLongLong(&ok);
                    if (!ok) {
                        if (error)
                            *error = formatError(xml) + QStringLiteral(": member 缺少有效的 ref");
                        return false;
                    }
                    m.role = attrs.value(QLatin1String("role")).toString();
                    relation.members.append(m);
                }
            }
            // "osm"、"meta"、"note" 等其他元素直接忽略
        } else if (xml.tokenType() == QXmlStreamReader::EndElement) {
            const auto name = xml.name();
            if (name == QLatin1String("node") && ctx == Context::Node) {
                out.addNode(std::move(node));
                ctx = Context::None;
            } else if (name == QLatin1String("way") && ctx == Context::Way) {
                out.addWay(std::move(way));
                ctx = Context::None;
            } else if (name == QLatin1String("relation") && ctx == Context::Relation) {
                out.addRelation(std::move(relation));
                ctx = Context::None;
            }
        }
    }
    // <bounds> 是权威范围，没有它（不少导出工具不写）就用解析中累计的节点范围兜底
    out.finalizeBounds();
    // characterOffset 按解码后的字符计数，含多字节字符时不会达到字节总数，
    // 因此解析成功结束时显式补报 1.0，保证进度条到达 100%
    if (progress && total > 0)
        progress(1.0);
    return true;
}

} // namespace osm
