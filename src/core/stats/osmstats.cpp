#include "stats/osmstats.h"
#include "model/osmdata.h"

#include <QHash>

#include <algorithm>

namespace osm {

OsmStats computeStats(const OsmData &data)
{
    OsmStats stats;
    // 元素计数直接取容器大小，O(1)
    stats.nodeCount = data.nodes.size();
    stats.wayCount = data.ways.size();
    stats.relationCount = data.relations.size();

    // 标签键计数：三容器一次遍历，QHash 按 key 累加
    QHash<QString, qint64> keyCounts;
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

    // 转成向量并排序：count 降序；并列时 key 升序，保证输出确定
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
