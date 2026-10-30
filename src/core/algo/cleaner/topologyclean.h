// ============================================================================
// topologyclean.h —— 拓扑问题自动清洗：孤立节点删除 / 重复节点合并 / 悬挂端点吸附
// 所属：src/core/algo/cleaner（osm_core 静态库）
//
// 作用：输入「一份完整数据 + 一次拓扑检查报告」，输出清洗后的数据与一份
//       CleanReport（各类修复的条数、跳过的条数与耗时）。
// 思路：判定口径只有一份——本模块不重新定义「什么算孤立节点/重复节点/悬挂边」，
//       而是消费 osm::qa::checkTopology 的问题清单（与面板、CSV 报告完全同源），
//       因此「检测报出来的」与「清洗改掉的」永远对得上，不会出现检查说 30 处、
//       清洗动了 28 处的口径分歧。
//       三类问题的处理策略刻意保守，宁可少改也不猜：
//         · 孤立节点：删。判据（无任何引用 + 无标签 + 不被关系引用）决定它不
//           承担任何信息，删掉不会丢数据。
//         · 重复节点：并。组内最小 id 为代表，其余节点的标签按键补齐到代表上
//           （代表已有的键优先），再把所有路径与关系的节点引用改指代表，最后
//           删掉多余节点。
//         · 悬挂端点：吸。只处理「确认断链」（端点邻域内确实还有别的道路却没
//           接上）；「待确认」的合法尽头路默认不动——把一条真实的乡村尽头路
//           强行接到 15 m 外的另一条路上，是把错数据写进结果，比不改更糟。
//           吸附时若投影点几乎落在既有节点上，就让两条路径共用该节点；否则把
//           端点搬到投影点并插入目标路径的对应线段中间，形成真正的拓扑连接。
//           立交（bridge / tunnel / layer）两端的路径一律不参与吸附：那是最
//           经典的误连场景——上跨与下穿的两条路本来就该是断开的。
//       三条顺序有讲究：先合并重复节点（路径引用表变了，后面的引用计数才准），
//       再吸附悬挂端点（端点可能正是某组的重复节点），最后统一扫一遍孤立节点
//       （合并与吸附都可能让某个无标签节点失去最后一个引用）。
//       所有修改都发生在内部的一份私有副本上：中途失败或取消时直接丢弃副本，
//       调用方手里的数据一个字节都没动——与 app::applyEdit 的约定一致。
// 调用：GUI 的 CleanWorker（一键自动清洗）；后续 CLI 子命令可复用同一实现。
// ============================================================================

#pragma once

#include "algo/qa/topologycheck.h"
#include "data/osm/osmdata.h"

#include <QString>

#include <atomic>
#include <functional>
#include <memory>

namespace osm {
namespace cleaner {

struct CleanOptions {
    // 各项是否执行。关掉某项只跳过修复，报告里仍按检查结果给出「跳过」计数
    bool mergeDuplicates = true;
    bool snapDangling = true;
    bool removeIsolated = true;

    // 是否连「待确认」的悬挂端点也吸附。默认 false：待确认意味着端点周边没有
    // 其他道路，符合合法尽头路的特征，移动它属于猜测而不是修错
    bool snapUnconfirmed = false;

    // 吸附半径（米）。应与检查用的 danglingNearbyMeters 一致：检查说「确认」
    // 的依据就是该半径内存在其他道路，半径变小会让部分确认项找不到目标
    double snapToleranceMeters = 15.0;

    // 投影点落在既有顶点该半径内时，直接共用该顶点而不插新点（米）。
    // 应与检查用的 duplicateToleranceMeters 一致：重复节点的判据就是「间距在
    // 该阈值内」。取 0.05 m 这类「几乎重合」的旧值会让吸附自己造出重复节点——
    // 投影点落在顶点旁 0.2 m 处，插进去的一对节点立刻又被复检报为重复组
    double joinVertexMeters = 0.5;

    // 清洗后不足两个节点（闭合环不足三个不同节点）的路径直接删除。
    // 只有合并重复节点可能造成这种退化：一条 [A, B] 的路径在 A、B 被合并后
    // 就成了零长度路径，留着会导出成空几何
    bool dropDegenerateWays = true;
};

struct CleanReport {
    // ---- 实际发生的修复（全部是真实改动数，不是预估）----
    qint64 removedIsolatedNodes = 0;   // 删除的孤立节点数
    qint64 mergedDuplicateGroups = 0;  // 合并的重复组数
    qint64 mergedDuplicateNodes = 0;   // 合并掉的节点数（每组「成员数 - 1」求和）
    qint64 snappedEndpoints = 0;       // 成功吸附的悬挂端点数
    qint64 joinedToExistingNodes = 0;  // 其中「直接并到既有节点上」的数量（其余为插点）
    qint64 removedWays = 0;            // 因退化被删除的路径数
    qint64 touchedWays = 0;            // 引用表被改动的路径数（去重）
    qint64 promotedMultilingualNames = 0;
    qint64 normalizedOnewayTags = 0;
    qint64 fixedRoundaboutOneway = 0;
    qint64 fixedMotorwayOneway = 0;

    // ---- 按策略跳过（不是失败，是「有意不改」）----
    qint64 skippedUnconfirmed = 0;  // 待确认的悬挂边（合法尽头路），逐「边」计
    qint64 skippedNonRoad = 0;      // 非 highway 路径的悬挂边，逐「边」计
    qint64 skippedStructured = 0;   // 桥梁/隧道/分层路径上的悬挂边，逐「边」计
    qint64 skippedStale = 0;        // 报告里的端点已不存在或已不再悬挂，逐「端点」计
    qint64 unresolvedEndpoints = 0; // 半径内找不到可吸附线段，逐「端点」计

    // 输入报告的问题明细被截断（超过 maxIssuesPerType）。三类的计数仍准确，
    // 但本次只能修复明细里那部分；再跑一次即可继续
    bool truncated = false;

    double elapsedMs = 0.0;
    // 非空表示清洗未完成：汇总数据、输入报告本身有错、被取消等。此时
    // CleanResult::data 为空，调用方手里的原数据未被修改
    QString error;

    bool ok() const { return error.isEmpty(); }
    qint64 totalRepairs() const
    {
        return removedIsolatedNodes + mergedDuplicateNodes + snappedEndpoints + removedWays
               + promotedMultilingualNames + normalizedOnewayTags
               + fixedRoundaboutOneway + fixedMotorwayOneway;
    }
    // 三类问题里被「有意放过」的总条数，供界面提示「还有多少没动」
    qint64 totalSkipped() const
    {
        return skippedUnconfirmed + skippedNonRoad + skippedStructured + skippedStale
               + unresolvedEndpoints;
    }
};

struct CleanResult {
    // 清洗后的完整数据；失败或取消时为空。成功时恒为一个新的 OsmData，
    // 源数据保持只读语义不变
    std::shared_ptr<OsmData> data;
    CleanReport report;
};

// 执行清洗。issues 必须是同一份 source 上的检查报告（checkTopology 的结果），
// options 里的半径应与该次检查的 TopologyOptions 对齐；progress 为单调进度
// 回调，cancel 置位后尽快返回，此时 report.error 为「清洗已取消」。
CleanResult cleanTopology(const OsmData &source, const qa::TopologyReport &issues,
                          const CleanOptions &options = {},
                          std::function<void(double)> progress = {},
                          std::atomic_bool *cancel = nullptr);

} // namespace cleaner
} // namespace osm
