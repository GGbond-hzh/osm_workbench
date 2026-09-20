#pragma once

// 统计模块：对 OsmData 做元素计数与标签分布统计。
// GUI（概览/标签分布表）与 CLI（--stats 输出）共同消费。

#include <QString>
#include <QVector>

namespace osm {

class OsmData;

// 单个标签键的出现次数
struct TagCount {
    QString key;
    qint64 count = 0;
};

// 一次统计的全部结果
struct OsmStats {
    qint64 nodeCount = 0;
    qint64 wayCount = 0;
    qint64 relationCount = 0;
    // 标签键分布：按 count 降序；count 相同时按 key 升序（保证输出确定、可测试）
    QVector<TagCount> tagKeyCounts;
};

// 统计 data 的元素数量与标签键分布（node/way/relation 的标签合并计数）
OsmStats computeStats(const OsmData &data);

} // namespace osm
