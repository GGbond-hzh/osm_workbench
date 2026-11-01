#include "editmodel.h"
#include <QSet>
#include <cmath>
#include <limits>
#include <stdexcept>
#include <utility>

namespace app {
namespace {
bool coordinate(double lon, double lat) {
    return std::isfinite(lon) && std::isfinite(lat) && lon >= -180 && lon <= 180 && lat >= -90 && lat <= 90;
}
template<class Hash> qint64 unusedId(const Hash &hash, qint64 start = -1) {
    while (hash.contains(start)) {
        if (start == std::numeric_limits<qint64>::min()) throw std::overflow_error("No free negative OSM ID");
        --start;
    }
    return start;
}
}
EditResult applyEdit(const osm::OsmData &source, const EditRequest &r)
{
    EditResult out;
    const auto fail = [&](const QString &s) { out.error = s; return out; };
    if (source.summaryOnly) return fail(QStringLiteral("编辑需要完整数据，不能修改汇总模型。"));
    if (r.type < 0 || r.type > 2) return fail(QStringLiteral("不支持的要素类型。"));
    QHash<qint64, QVector<qint64>> changedWays;
    if (r.deleteNode) {
        if (r.type != 0 || !r.id || !source.nodes.contains(r.id))
            return fail(QStringLiteral("请读取或选中当前文件中已存在的节点后再删除。"));
        for (const auto &relation : source.relations)
            for (const auto &member : relation.members)
                if (member.type == osm::RelationMember::Type::Node && member.ref == r.id)
                    return fail(QStringLiteral("节点 %1 是关系 %2 的成员，请先在关系属性中处理该成员再删除节点。")
                                .arg(r.id).arg(relation.id));
        for (const auto &way : source.ways) {
            if (!way.nodeIds.contains(r.id)) continue;
            auto refs = way.nodeIds;
            const bool closed = refs.size() > 1 && refs.first() == refs.last();
            refs.removeAll(r.id);
            if (closed && !refs.isEmpty() && refs.first() != refs.last()) refs.append(refs.first());
            const QSet<qint64> distinct(refs.cbegin(), refs.cend());
            if (distinct.size() < (closed ? 3 : 2))
                return fail(QStringLiteral("不能删除节点 %1：路径 %2 删除后不足%3个不同节点。请先编辑或调整该路径。")
                            .arg(r.id).arg(way.id).arg(closed ? 3 : 2));
            for (int i = 1; i < refs.size(); ++i)
                if (refs[i] == refs[i - 1])
                    return fail(QStringLiteral("不能删除节点 %1：会使路径 %2 出现相邻重复节点。请先调整路径。")
                                .arg(r.id).arg(way.id));
            changedWays.insert(way.id, std::move(refs));
        }
    }
    QSet<QString> keys;
    for (const auto &tag : r.tags) {
        if (tag.key.trimmed().isEmpty() || tag.key != tag.key.trimmed() || tag.value.trimmed().isEmpty())
            return fail(QStringLiteral("标签键和值不能为空，键首尾不能有空格；删除标签请删除该行。"));
        if (keys.contains(tag.key)) return fail(QStringLiteral("标签键不能重复：%1").arg(tag.key));
        keys.insert(tag.key);
    }
    if (r.type == 0 && !r.deleteNode) {
        if (!coordinate(r.lon, r.lat)) return fail(QStringLiteral("经纬度超出范围或不是有效数字。"));
        if (r.id && !source.nodes.contains(r.id)) return fail(QStringLiteral("找不到指定节点。"));
    } else if (r.type==1) {
        if (r.id && !source.ways.contains(r.id)) return fail(QStringLiteral("找不到指定路径。"));
        if (!r.coordinates.isEmpty() && (!r.nodeIds.isEmpty() || r.id))
            return fail(QStringLiteral("坐标建线仅用于新路径，且不能同时填写引用节点。"));
        for (const auto &point : r.coordinates)
            if (!coordinate(point.x(), point.y())) return fail(QStringLiteral("路径包含无效经纬度。"));
        if (r.coordinates.isEmpty()) {
            QSet<qint64> distinct;
            for (auto id : r.nodeIds) {
                if (!source.nodes.contains(id) && (!r.id || !source.ways[r.id].nodeIds.contains(id)))
                    return fail(QStringLiteral("引用节点不存在：%1").arg(id));
                distinct.insert(id);
            }
            if (distinct.size() < (r.area ? 3 : 2)) return fail(QStringLiteral("路线至少需要两个不同节点，区域至少需要三个不同节点。"));
            for (int i = 1; i < r.nodeIds.size(); ++i)
                if (r.nodeIds[i] == r.nodeIds[i-1]) return fail(QStringLiteral("相邻引用节点不能相同。"));
        } else {
            QSet<QPair<double,double>> distinct;
            for (const auto &point : r.coordinates) distinct.insert({point.x(), point.y()});
            if (distinct.size() < (r.area ? 3 : 2)) return fail(QStringLiteral("路线至少需要两个不同坐标，区域至少需要三个不同坐标。"));
            for (int i = 1; i < r.coordinates.size(); ++i)
                if (r.coordinates[i] == r.coordinates[i-1]) return fail(QStringLiteral("相邻坐标不能相同。"));
        }
        if (r.area) for (const auto &tag : r.tags)
            if (tag.key == QLatin1String("area") && tag.value != QLatin1String("yes"))
                return fail(QStringLiteral("区域的 area 标签应为 yes。"));
    }
    if (r.type==2) {
        if (!r.id || !source.relations.contains(r.id)) return fail(QStringLiteral("关系编辑需要已存在的关系 ID。"));
        if (r.members.isEmpty()) return fail(QStringLiteral("关系至少保留一个成员。"));
        for (const auto &member:r.members) {
            bool exists = member.type==osm::RelationMember::Type::Node ? source.nodes.contains(member.ref) :
                          member.type==osm::RelationMember::Type::Way ? source.ways.contains(member.ref) : source.relations.contains(member.ref);
            if (!exists) {
                // Existing unresolved extract references may be retained when editing tags.
                for (const auto &old:source.relations[r.id].members)
                    if(old.type==member.type&&old.ref==member.ref){exists=true;break;}
            }
            if (!member.ref||!exists) return fail(QStringLiteral("新引用的关系成员不存在：%1").arg(member.ref));
        }
    }
    // Work on a private copy: validation, allocation or map preparation failure
    // must never partially change the document used by the GUI or exporters.
    auto data = std::make_shared<osm::OsmData>(source);
    if (r.deleteNode) {
        data->nodes.remove(r.id);
        for (auto it = changedWays.cbegin(); it != changedWays.cend(); ++it)
            data->ways[it.key()].nodeIds = it.value();
        out.id = r.id;
    } else if (r.type == 0) {
        out.id = r.id ? r.id : unusedId(data->nodes);
        osm::Node node{out.id, r.lat, r.lon, r.tags};
        if (r.id) node.timestampMs = source.nodes[r.id].timestampMs;
        data->addNode(std::move(node));
    } else if (r.type==1) {
        osm::Way way; way.id = r.id ? r.id : unusedId(data->ways); way.tags = r.tags; way.nodeIds = r.nodeIds;
        if (r.id) way.timestampMs = source.ways[r.id].timestampMs;
        if (!r.coordinates.isEmpty()) {
            qint64 next = -1;
            for (int i = 0; i < r.coordinates.size(); ++i) {
                const auto &point = r.coordinates[i];
                if (i + 1 == r.coordinates.size() && point == r.coordinates.first()) {
                    way.nodeIds.append(way.nodeIds.first()); continue;
                }
                const qint64 id = unusedId(data->nodes, next); next = id;
                data->addNode(osm::Node{id, point.y(), point.x(), {}}); way.nodeIds.append(id);
            }
        }
        if (r.area && way.nodeIds.first() != way.nodeIds.last()) way.nodeIds.append(way.nodeIds.first());
        if (r.area && !keys.contains(QStringLiteral("area"))) way.tags.append({QStringLiteral("area"), QStringLiteral("yes")});
        out.id = way.id; data->addWay(std::move(way));
    }
    if (r.type==2) {
        osm::Relation relation;relation.id=r.id;relation.tags=r.tags;relation.members=r.members;
        relation.timestampMs = source.relations[r.id].timestampMs;
        out.id=r.id;data->addRelation(std::move(relation));
    }
    // Exact extent after moving existing nodes; stale source <bounds> is not a
    // geometry constraint. Relations and all way references remain untouched.
    data->bounds = {}; data->nodeExtent = {};
    for (const auto &node : std::as_const(data->nodes)) {
        auto &b = data->nodeExtent;
        if (!b.valid) b = {true, node.lat, node.lon, node.lat, node.lon};
        else { b.minLon = qMin(b.minLon,node.lon); b.maxLon = qMax(b.maxLon,node.lon);
               b.minLat = qMin(b.minLat,node.lat); b.maxLat = qMax(b.maxLat,node.lat); }
    }
    data->bounds = data->nodeExtent; out.data = std::move(data); return out;
}
}
