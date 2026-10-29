// ============================================================================
// issuecounts.h —— 仪表盘使用的原始问题计数
// 所属：src/app（osm_workbench 可执行目标）
//
// 作用：把拓扑与道路属性报告转换为只读计数快照。仪表盘只展示检测到了什么，
//       不计算总分、维度分、等级或任何质量评价结论。
// 思路：评分算法不属于当前需求，后续质量评价模块可直接消费此快照；在此之前
//       总分环与雷达图保持占位，问题分布和修复前后对比使用这里的原始计数。
// ============================================================================

#pragma once

#include "algo/qa/attributecheck.h"
#include "algo/qa/topologycheck.h"

#include <QtGlobal>

namespace app {

struct IssueSnapshot {
    bool valid = false;
    bool topologyAvailable = false;
    bool attributesAvailable = false;

    qint64 confirmedDangling = 0;
    qint64 unconfirmedDangling = 0;
    qint64 isolatedNodes = 0;
    qint64 duplicateGroups = 0;
    qint64 duplicateNodes = 0;
    qint64 missingRoadNames = 0;
    qint64 roadClassSuggestions = 0;
    qint64 onewayIssues = 0;

    qint64 totalIssues() const
    {
        return confirmedDangling + unconfirmedDangling + isolatedNodes
               + duplicateGroups + missingRoadNames + roadClassSuggestions
               + onewayIssues;
    }

    bool complete() const { return topologyAvailable && attributesAvailable; }
};

inline IssueSnapshot makeIssueSnapshot(const osm::qa::TopologyReport *topology,
                                       const osm::qa::AttributeReport *attributes)
{
    IssueSnapshot snapshot;
    snapshot.topologyAvailable = topology && topology->ok();
    snapshot.attributesAvailable = attributes && attributes->ok();
    if (snapshot.topologyAvailable) {
        snapshot.confirmedDangling = topology->danglingConfirmedCount;
        snapshot.unconfirmedDangling = qMax<qint64>(
            0, topology->danglingCount - topology->danglingConfirmedCount);
        snapshot.isolatedNodes = topology->isolatedCount;
        snapshot.duplicateGroups = topology->duplicateGroupCount;
        snapshot.duplicateNodes = topology->duplicateNodeCount;
    }
    if (snapshot.attributesAvailable) {
        snapshot.missingRoadNames = attributes->counts[0];
        snapshot.roadClassSuggestions = attributes->counts[1];
        snapshot.onewayIssues = attributes->counts[2];
    }
    snapshot.valid = snapshot.topologyAvailable || snapshot.attributesAvailable;
    return snapshot;
}

} // namespace app
