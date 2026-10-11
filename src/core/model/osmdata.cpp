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

#include "model/osmdata.h"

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
    sourceFile.clear();
}

bool OsmData::isEmpty() const
{
    return summaryOnly
        ? summaryNodeCount == 0 && summaryWayCount == 0 && summaryRelationCount == 0
        : nodes.isEmpty() && ways.isEmpty() && relations.isEmpty();
}

void OsmData::addNode(const Node &node)
{
    if (!summaryOnly) {
        nodes.insert(node.id, node);
        return;
    }
    ++summaryNodeCount;
    countTags(node.tags, summaryTagKeyCounts);
}

void OsmData::addWay(const Way &way)
{
    if (!summaryOnly) {
        ways.insert(way.id, way);
        return;
    }
    ++summaryWayCount;
    countTags(way.tags, summaryTagKeyCounts);
}

void OsmData::addRelation(const Relation &relation)
{
    if (!summaryOnly) {
        relations.insert(relation.id, relation);
        return;
    }
    ++summaryRelationCount;
    countTags(relation.tags, summaryTagKeyCounts);
}

} // namespace osm
