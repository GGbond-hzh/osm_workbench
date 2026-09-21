#include "stats/osmstats.h"
#include "model/osmdata.h"

#include <QHash>

#include <algorithm>

namespace osm {

OsmStats computeStats(const OsmData &data)
{
    OsmStats stats;
    QHash<QString, qint64> keyCounts;
    if (data.summaryOnly) {
        stats.nodeCount = data.summaryNodeCount;
        stats.wayCount = data.summaryWayCount;
        stats.relationCount = data.summaryRelationCount;
        keyCounts = data.summaryTagKeyCounts;
    } else {
        stats.nodeCount = data.nodes.size();
        stats.wayCount = data.ways.size();
        stats.relationCount = data.relations.size();
        const auto countTags = [&keyCounts](const QVector<Tag> &tags) {
            for (const Tag &t : tags)
                ++keyCounts[t.key];
        };
        for (auto it = data.nodes.cbegin(); it != data.nodes.cend(); ++it)
            countTags(it.value().tags);
        for (auto it = data.ways.cbegin(); it != data.ways.cend(); ++it)
            countTags(it.value().tags);
        for (auto it = data.relations.cbegin(); it != data.relations.cend(); ++it)
            countTags(it.value().tags);
    }

    stats.tagKeyCounts.reserve(keyCounts.size());
    for (auto it = keyCounts.cbegin(); it != keyCounts.cend(); ++it)
        stats.tagKeyCounts.append(TagCount{it.key(), it.value()});
    std::sort(stats.tagKeyCounts.begin(), stats.tagKeyCounts.end(),
              [](const TagCount &a, const TagCount &b) {
                  if (a.count != b.count)
                      return a.count > b.count;
                  return a.key < b.key;
              });
    return stats;
}

} // namespace osm
