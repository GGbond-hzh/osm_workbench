// ============================================================================
// editmodel.cpp —— 编辑请求的校验与执行、撤销补丁、粘贴请求
// 所属：src/app（osm_workbench 可执行目标）
//
// 作用：实现 applyEdit（校验 + 产新快照 + 记录可逆补丁）、applyPatch
//      （按补丁写入前后状态）与 pasteRequest（剪贴板 → 新建请求）。
// 思路：校验全部前置，任何一条不通过都直接返回错误、不碰数据；通过后在
//      source 的私有副本上改，最后统一重算范围，因此失败/取消永远不会留下
//      半个编辑。被改动要素的 id 在改的过程中顺手收集，末尾一次性对比
//      source 与副本生成补丁——比在每个分支里手写「旧值」不容易漏。
// 调用：AppController::startEditTask 的后台线程；tests/tst_editmodel.cpp。
// ============================================================================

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

// 节点范围与文件范围一起重算。编辑后一个节点都不剩时范围必须回到「无效」，
// 否则画布会拿着旧范围画一张空地图；生效后的范围以实际节点为准，文件里声明的
// <bounds> 只描述原文件，编辑后不再成立。
void recomputeExtent(osm::OsmData &data) {
    data.bounds = {}; data.nodeExtent = {};
    for (const auto &node : std::as_const(data.nodes)) {
        auto &b = data.nodeExtent;
        if (!b.valid) b = {true, node.lat, node.lon, node.lat, node.lon};
        else { b.minLon = qMin(b.minLon, node.lon); b.maxLon = qMax(b.maxLon, node.lon);
               b.minLat = qMin(b.minLat, node.lat); b.maxLat = qMax(b.maxLat, node.lat); }
    }
    data.bounds = data.nodeExtent;
}

template <class T>
void recordChange(QVector<EditChange<T>> &changes, QSet<qint64> &seen, qint64 id,
                  const QHash<qint64, T> &before, const QHash<qint64, T> &after) {
    if (seen.contains(id)) return;
    seen.insert(id);
    EditChange<T> change;
    change.id = id;
    change.hadBefore = before.contains(id);
    if (change.hadBefore) change.before = before.value(id);
    change.hasAfter = after.contains(id);
    if (change.hasAfter) change.after = after.value(id);
    changes.append(std::move(change));
}

template <class T>
void writeChanges(QHash<qint64, T> &target, const QVector<EditChange<T>> &changes, bool forward) {
    for (const auto &change : changes) {
        const bool exists = forward ? change.hasAfter : change.hadBefore;
        if (exists) target.insert(change.id, forward ? change.after : change.before);
        else target.remove(change.id);
    }
}
} // namespace

bool areaWay(const osm::Way &way)
{
    for (const auto &tag : way.tags)
        if (tag.key == QLatin1String("area")) return tag.value == QLatin1String("yes");
    return false;
}

EditResult applyEdit(const osm::OsmData &source, const EditRequest &r)
{
    EditResult out;
    const auto fail = [&](const QString &s) { out.error = s; return out; };
    if (source.summaryOnly) return fail(QStringLiteral("编辑需要完整数据，不能修改汇总模型。"));
    if (r.type < 0 || r.type > 2) return fail(QStringLiteral("不支持的要素类型。"));
    QHash<qint64, QVector<qint64>> changedWays;
    if (r.remove) {
        if (!r.id) return fail(QStringLiteral("请先选中当前文件中已存在的要素再删除。"));
        if (r.type == 0) {
            if (!source.nodes.contains(r.id)) return fail(QStringLiteral("找不到要删除的节点 %1。").arg(r.id));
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
        } else if (r.type == 1) {
            if (!source.ways.contains(r.id)) return fail(QStringLiteral("找不到要删除的路径 %1。").arg(r.id));
            for (const auto &relation : source.relations)
                for (const auto &member : relation.members)
                    if (member.type == osm::RelationMember::Type::Way && member.ref == r.id)
                        return fail(QStringLiteral("路径 %1 是关系 %2 的成员，请先在关系属性中处理该成员再删除路径。")
                                    .arg(r.id).arg(relation.id));
        } else {
            if (!source.relations.contains(r.id)) return fail(QStringLiteral("找不到要删除的关系 %1。").arg(r.id));
            for (const auto &relation : source.relations) {
                if (relation.id == r.id) continue;
                for (const auto &member : relation.members)
                    if (member.type == osm::RelationMember::Type::Relation && member.ref == r.id)
                        return fail(QStringLiteral("关系 %1 仍被关系 %2 引用，请先处理上层关系的成员。")
                                    .arg(r.id).arg(relation.id));
            }
        }
    }
    QSet<QString> keys;
    for (const auto &tag : r.tags) {
        if (tag.key.trimmed().isEmpty() || tag.key != tag.key.trimmed() || tag.value.trimmed().isEmpty())
            return fail(QStringLiteral("标签键和值不能为空，键首尾不能有空格；删除标签请删除该行。"));
        if (keys.contains(tag.key)) return fail(QStringLiteral("标签键不能重复：%1").arg(tag.key));
        keys.insert(tag.key);
    }
    if (!r.remove) {
        if (r.type == 0) {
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
        } else {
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
    }
    // Work on a private copy: validation, allocation or map preparation failure
    // must never partially change the document used by the GUI or exporters.
    auto data = std::make_shared<osm::OsmData>(source);
    QVector<qint64> touchedNodes, touchedWays, touchedRelations;
    if (r.remove) {
        if (r.type == 0) {
            data->nodes.remove(r.id);
            touchedNodes.append(r.id);
            for (auto it = changedWays.cbegin(); it != changedWays.cend(); ++it) {
                data->ways[it.key()].nodeIds = it.value();
                touchedWays.append(it.key());
            }
            out.id = r.id;
            out.label = QStringLiteral("删除节点 %1").arg(r.id);
        } else if (r.type == 1) {
            const auto way = data->ways.value(r.id);
            data->ways.remove(r.id);
            touchedWays.append(r.id);
            // 只清掉「仅这条路径在用、没有标签、也不是关系成员」的节点：留着它们
            // 会在画布上变成一片孤立点。有标签的节点（POI）和别的路径也在用的
            // 节点原地保留——删路径不该顺手删掉别人共享的几何。
            QSet<qint64> referenced, relationNodes;
            for (auto it = data->ways.cbegin(); it != data->ways.cend(); ++it)
                for (qint64 ref : it->nodeIds) referenced.insert(ref);
            for (const auto &relation : std::as_const(data->relations))
                for (const auto &member : relation.members)
                    if (member.type == osm::RelationMember::Type::Node) relationNodes.insert(member.ref);
            for (qint64 ref : std::as_const(way.nodeIds)) {
                if (referenced.contains(ref) || relationNodes.contains(ref)) continue;
                const auto node = data->nodes.constFind(ref);
                if (node == data->nodes.cend() || !node->tags.isEmpty()) continue;
                data->nodes.remove(ref);
                touchedNodes.append(ref);
            }
            out.id = r.id;
            out.label = QStringLiteral("删除路径 %1").arg(r.id);
        } else {
            data->relations.remove(r.id);
            touchedRelations.append(r.id);
            out.id = r.id;
            out.label = QStringLiteral("删除关系 %1").arg(r.id);
        }
    } else if (r.type == 0) {
        out.id = r.id ? r.id : unusedId(data->nodes);
        osm::Node node{out.id, r.lat, r.lon, r.tags};
        if (r.id) node.timestampMs = source.nodes[r.id].timestampMs;
        touchedNodes.append(out.id);
        data->addNode(std::move(node));
        out.label = r.id ? QStringLiteral("修改节点 %1").arg(r.id) : QStringLiteral("新增节点");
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
                touchedNodes.append(id);
            }
        }
        if (r.area && way.nodeIds.first() != way.nodeIds.last()) way.nodeIds.append(way.nodeIds.first());
        if (r.area && !keys.contains(QStringLiteral("area"))) way.tags.append({QStringLiteral("area"), QStringLiteral("yes")});
        touchedWays.append(way.id);
        out.id = way.id;
        out.label = r.id ? QStringLiteral("修改路径 %1").arg(r.id)
                         : (r.area ? QStringLiteral("新增区域") : QStringLiteral("新增路径"));
        data->addWay(std::move(way));
    } else {
        osm::Relation relation;relation.id=r.id;relation.tags=r.tags;relation.members=r.members;
        relation.timestampMs = source.relations[r.id].timestampMs;
        touchedRelations.append(r.id);
        out.id=r.id;
        out.label = QStringLiteral("修改关系 %1").arg(r.id);
        data->addRelation(std::move(relation));
    }
    // Exact extent after moving existing nodes; stale source <bounds> is not a
    // geometry constraint. Relations and all way references remain untouched.
    recomputeExtent(*data);
    auto patch = std::make_shared<EditPatch>();
    // 三种要素的 id 各自独立编号，去重集合必须分开：节点 5 与路径 5 是两回事
    QSet<qint64> seenNodes, seenWays, seenRelations;
    for (qint64 id : std::as_const(touchedNodes)) recordChange(patch->nodes, seenNodes, id, source.nodes, data->nodes);
    for (qint64 id : std::as_const(touchedWays)) recordChange(patch->ways, seenWays, id, source.ways, data->ways);
    for (qint64 id : std::as_const(touchedRelations)) recordChange(patch->relations, seenRelations, id, source.relations, data->relations);
    patch->label = out.label;
    out.patch = std::move(patch);
    out.data = std::move(data);
    return out;
}

EditResult applyPatch(const osm::OsmData &source, const EditPatch &patch, bool forward)
{
    EditResult out;
    if (source.summaryOnly) {
        out.error = QStringLiteral("编辑需要完整数据，不能修改汇总模型。");
        return out;
    }
    auto data = std::make_shared<osm::OsmData>(source);
    writeChanges(data->nodes, patch.nodes, forward);
    writeChanges(data->ways, patch.ways, forward);
    writeChanges(data->relations, patch.relations, forward);
    recomputeExtent(*data);
    out.label = patch.label;
    out.data = std::move(data);
    return out;
}

EditRequest pasteRequest(const EditClipboard &clipboard, bool hasAnchor,
                         double anchorLon, double anchorLat, int pasteIndex)
{
    EditRequest request;
    if (!clipboard.valid) return request;
    request.type = clipboard.type;
    request.area = clipboard.area;
    request.tags = clipboard.tags;
    // 平移量：有锚点就把几何中心放到锚点，右键「粘贴到此处」才落在鼠标下；
    // 没有锚点（Ctrl+V）按粘贴次数错开，连续粘贴不会全部叠在原位找不着。
    double dx = 0, dy = 0;
    if (hasAnchor) {
        double sumLon = 0, sumLat = 0;
        for (const auto &point : clipboard.coordinates) { sumLon += point.x(); sumLat += point.y(); }
        const double count = clipboard.coordinates.isEmpty() ? 1.0 : double(clipboard.coordinates.size());
        dx = anchorLon - sumLon / count;
        dy = anchorLat - sumLat / count;
    } else {
        const double step = 0.0004 * std::max(1, pasteIndex);
        dx = step; dy = -step;
    }
    if (clipboard.type == 0) {
        const QPointF point = clipboard.coordinates.isEmpty() ? QPointF() : clipboard.coordinates.first();
        request.lon = point.x() + dx;
        request.lat = point.y() + dy;
    } else {
        request.coordinates.reserve(clipboard.coordinates.size());
        for (const auto &point : clipboard.coordinates) request.coordinates.append(point + QPointF(dx, dy));
    }
    return request;
}
}
