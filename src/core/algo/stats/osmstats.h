// ============================================================================
// osmstats.h —— 统计结果类型 OsmStats / TagCount
// 所属：src/core/stats（osm_core 静态库）
//
// 作用：定义统计输出：元素计数（节点/路径/关系）与标签分布列表 tagKeyCounts。
// 思路：纯结果结构；排序规则（count 降序、同 count 按 key 升序）在
//       computeStats() 中固定，保证 CLI 输出与 GUI 表格次序稳定可复现。
// 调用：computeStats() 产出；CLI printStats 与 AppController 消费。
// ============================================================================

#pragma once

#include <QString>
#include <QVector>

namespace osm {

class OsmData;

struct TagCount {
    QString key;
    qint64 count = 0;
};

struct OsmStats {
    qint64 nodeCount = 0;
    qint64 wayCount = 0;
    qint64 relationCount = 0;
    // 按 count 降序；count 相同按 key 升序
    QVector<TagCount> tagKeyCounts;
};

OsmStats computeStats(const OsmData &data);

} // namespace osm
