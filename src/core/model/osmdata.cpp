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
