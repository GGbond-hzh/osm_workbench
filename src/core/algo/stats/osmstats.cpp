// ============================================================================
// osmstats.cpp —— computeStats() 实现（两种存储模式统一出口）
// 所属：src/core/stats（osm_core 静态库）
//
// 作用：普通模式遍历三个容器统计元素数与标签键频次；summaryOnly 模式直接
//       读取解析期累计的汇总字段（tst_stats 验证两者结果等价）。
// 思路：单遍 O(n) 遍历 + O(k log k) 排序（k = 不同标签键数）；
//       排序固定为 count 降序、同 count 按 key 升序。
// 调用：CLI --stats 与 AppController::onParseFinished 调用。
// ============================================================================

#include "algo/stats/osmstats.h"
#include "data/osm/osmdata.h"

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
