#include "parser/xmlparser.h"
#include "model/osmdata.h"

#include <QXmlStreamReader>

namespace osm {

// 错误信息统一带行/列定位，便于用户在原始文件中排查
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
    // total 用于进度计算；对不可 seek 的流 size() 可能为 0，此时不上报进度
    const qint64 total = in.size();

    // 解析状态机上下文：当前处于哪个元素的内部（决定 tag/nd/member 归集到谁）
    enum class Context { None, Node, Way, Relation };
    Context ctx = Context::None;
    // 当前元素的暂存区，遇到结束标签才入库（OSM XML 中子元素在父元素之后）
    Node node;
    Way way;
    Relation relation;
    double lastReported = -1.0;

    // 主循环：QXmlStreamReader 拉取式遍历 token，单遍扫描
    while (!xml.atEnd()) {
        // 每轮检查取消标志，支持 GUI 中途取消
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

        // 进度上报：characterOffset 是解码后的字符偏移，按 0.1% 增量节流，
        // 避免对回调方（GUI 队列）造成风暴
        if (progress && total > 0) {
            const qint64 offset = xml.characterOffset();
            if (offset >= 0) {
                const double p = double(offset) / double(total);
                if (p - lastReported >= 0.001) {
                    lastReported = p;
                    progress(p);
                }
            }
        }

        if (xml.tokenType() == QXmlStreamReader::StartElement) {
            const auto name = xml.name();
            const auto attrs = xml.attributes();

            if (name == QLatin1String("bounds")) {
                // <bounds> 通常位于 <osm> 开头，记录数据覆盖范围
                out.bounds.valid = true;
                out.bounds.minLat = attrs.value(QLatin1String("minlat")).toDouble();
                out.bounds.minLon = attrs.value(QLatin1String("minlon")).toDouble();
                out.bounds.maxLat = attrs.value(QLatin1String("maxlat")).toDouble();
                out.bounds.maxLon = attrs.value(QLatin1String("maxlon")).toDouble();
            } else if (name == QLatin1String("node")) {
                // 进入 node 元素：解析 id/lat/lon（缺一即视为非法数据）
                ctx = Context::Node;
                node = Node{};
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
                // 进入 way 元素：解析 id
                ctx = Context::Way;
                way = Way{};
                bool okId = false;
                way.id = attrs.value(QLatin1String("id")).toLongLong(&okId);
                if (!okId) {
                    if (error)
                        *error = formatError(xml) + QStringLiteral(": way 缺少有效的 id");
                    return false;
                }
            } else if (name == QLatin1String("relation")) {
                // 进入 relation 元素：解析 id
                ctx = Context::Relation;
                relation = Relation{};
                bool okId = false;
                relation.id = attrs.value(QLatin1String("id")).toLongLong(&okId);
                if (!okId) {
                    if (error)
                        *error = formatError(xml) + QStringLiteral(": relation 缺少有效的 id");
                    return false;
                }
            } else if (name == QLatin1String("tag")) {
                // <tag> 归集到当前上下文对应的元素
                const Tag tag{attrs.value(QLatin1String("k")).toString(),
                              attrs.value(QLatin1String("v")).toString()};
                switch (ctx) {
                case Context::Node: node.tags.append(tag); break;
                case Context::Way: way.tags.append(tag); break;
                case Context::Relation: relation.tags.append(tag); break;
                case Context::None: break; // 元素外的游离 <tag> 忽略
                }
            } else if (name == QLatin1String("nd")) {
                // <nd> 仅在 way 内有效：记录路径引用的节点 id（保持文件顺序）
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
                // <member> 仅在 relation 内有效：类型 + 引用 id + 角色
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
            // 结束标签：当前元素完整，入库并复位上下文
            const auto name = xml.name();
            if (name == QLatin1String("node") && ctx == Context::Node) {
                out.nodes.insert(node.id, node);
                ctx = Context::None;
            } else if (name == QLatin1String("way") && ctx == Context::Way) {
                out.ways.insert(way.id, way);
                ctx = Context::None;
            } else if (name == QLatin1String("relation") && ctx == Context::Relation) {
                out.relations.insert(relation.id, relation);
                ctx = Context::None;
            }
        }
    }
    // characterOffset 按解码后的字符计数，含多字节 UTF-8 字符时达不到字节总数，
    // 因此解析成功结束时显式补报 1.0，保证进度条到达 100%（接口契约要求）
    if (progress && total > 0)
        progress(1.0);
    return true;
}

} // namespace osm
