// ============================================================================
// osmdata.cpp —— OsmData 的实现（clear / isEmpty / add* / summaryOnly 分叉）
// 所属：src/core/model（osm_core 静态库）
//
// 作用：实现 osmdata.h 声明的成员：clear() 复位全部状态；三个 add* 入口按
//       summaryOnly 分叉（普通模式插入 QHash，汇总模式只累加计数与标签频次）。
// 思路：入库逻辑集中在一处，解析器无需关心存储模式；匿名命名空间的
//       countTags() 是汇总模式累计标签键频次的小工具。
// 调用：各解析器逐元素调用 add*；统计、io 读写器读取各字段。
// ============================================================================

#include "data/osm/osmdata.h"

namespace osm {

namespace {
void countTags(const QVector<Tag> &tags, QHash<QString, qint64> &counts)
{
    for (const Tag &tag : tags)
        ++counts[tag.key];
}
}

void OsmData::clear()
{
    nodes.clear();
    ways.clear();
    relations.clear();
    summaryNodeCount = 0;
    summaryWayCount = 0;
    summaryRelationCount = 0;
    summaryTagKeyCounts.clear();
    bounds = Bounds{};
    nodeExtent = Bounds{};
    sourceFile.clear();
}

bool OsmData::isEmpty() const
{
    return summaryOnly
        ? summaryNodeCount == 0 && summaryWayCount == 0 && summaryRelationCount == 0
        : nodes.isEmpty() && ways.isEmpty() && relations.isEmpty();
}

void OsmData::extendBounds(const Node &node)
{
    // 范围累计放在模式分叉之前：两种模式都要，且 summaryOnly 下节点不入库，
    // 这是唯一还能拿到经纬度的时机。
    if (!nodeExtent.valid) {
        nodeExtent.valid = true;
        nodeExtent.minLat = nodeExtent.maxLat = node.lat;
        nodeExtent.minLon = nodeExtent.maxLon = node.lon;
    } else {
        nodeExtent.minLat = qMin(nodeExtent.minLat, node.lat);
        nodeExtent.maxLat = qMax(nodeExtent.maxLat, node.lat);
        nodeExtent.minLon = qMin(nodeExtent.minLon, node.lon);
        nodeExtent.maxLon = qMax(nodeExtent.maxLon, node.lon);
    }

}

void OsmData::addNode(const Node &node)
{
    if (retainElement && !retainElement(RelationMember::Type::Node, node.id)) return;
    extendBounds(node);
    if (!summaryOnly) {
        nodes.insert(node.id, node);
        return;
    }
    ++summaryNodeCount;
    countTags(node.tags, summaryTagKeyCounts);
}

void OsmData::finalizeBounds()
{
    // 文件自己声明了范围就以它为准——那是数据生产方给的权威值，可能比要素
    // 实际占据的范围大（保留边距）。只有没声明时（PBF、部分 XML）才用推导值兜底。
    if (!bounds.valid)
        bounds = nodeExtent;
}

void OsmData::addWay(const Way &way)
{
    if (retainElement && !retainElement(RelationMember::Type::Way, way.id)) return;
    if (!summaryOnly) {
        ways.insert(way.id, way);
        return;
    }
    ++summaryWayCount;
    countTags(way.tags, summaryTagKeyCounts);
}

void OsmData::addRelation(const Relation &relation)
{
    if (retainElement && !retainElement(RelationMember::Type::Relation, relation.id)) return;
    if (!summaryOnly) {
        relations.insert(relation.id, relation);
        return;
    }
    ++summaryRelationCount;
    countTags(relation.tags, summaryTagKeyCounts);
}

void OsmData::addNode(Node &&node)
{
    if (retainElement && !retainElement(RelationMember::Type::Node, node.id)) return;
    if (summaryOnly) { addNode(static_cast<const Node &>(node)); return; }
    extendBounds(node);
    nodes.insert(node.id, std::move(node));
}
void OsmData::addWay(Way &&way)
{
    if (retainElement && !retainElement(RelationMember::Type::Way, way.id)) return;
    if (summaryOnly) { addWay(static_cast<const Way &>(way)); return; }
    ways.insert(way.id, std::move(way));
}
void OsmData::addRelation(Relation &&relation)
{
    if (retainElement && !retainElement(RelationMember::Type::Relation, relation.id)) return;
    if (summaryOnly) { addRelation(static_cast<const Relation &>(relation)); return; }
    relations.insert(relation.id, std::move(relation));
}

} // namespace osm
