// ============================================================================
// issuecounts.h —— 仪表盘使用的原始问题计数
// 所属：src/app（osm_workbench 可执行目标）
//
// 作用：保存全量问题计数，与四维评分报告分开使用。评分逻辑位于 core/algo/qa/qualityscore。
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
