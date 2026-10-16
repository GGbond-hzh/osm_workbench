// ============================================================================
// topologycheck.h —— 拓扑质检：问题结构、检查选项与报告
// 所属：src/core/qa（osm_core 静态库）
//
// 作用：定义三个拓扑检查项（悬挂边 / 孤立节点 / 重复节点）的统一输入
//       TopologyOptions、输出 TopologyReport，以及统一入口 checkTopology()；
//       另提供问题清单的 CSV 写出 writeIssueCsv() 供 CLI 与界面共用。
// 思路：与 stats/osmstats.h 同构——纯结果结构 + 自由函数，算法与结果分离，
//       命令行与图形界面共用同一份实现，因此不会出现第二套判定口径。
//       计数与明细分离：maxIssuesPerType 只截断明细列表（省级数据下问题动辄
//       几十万条，全量存进内存与表格都不划算），*Count 字段始终是全量真实值，
//       报告里的数字因此不会自相矛盾。
//       三个检查项在一次遍历里各取所需，调用方也可只打开其中一项。
// 调用：必须在完整模式（OsmData::summaryOnly == false）的数据上调用——界面
//       的 AppController 为省内存用的是汇总模式，那种数据不含任何要素，本
//       函数会直接拒绝并把原因写进 error，避免静默返回「零问题」的假结果。
// ============================================================================

#pragma once

#include "data/osm/osmdata.h"

#include <QString>
#include <QVector>

#include <atomic>
#include <functional>

QT_BEGIN_NAMESPACE
class QIODevice;
QT_END_NAMESPACE

namespace osm {
namespace qa {

// 检查项。三项共用一套问题结构，type 决定消费端如何解读 id / relatedIds。
enum class IssueType {
    DanglingEdge,  // 悬挂边：路径端点未与其他任何路径连接
    IsolatedNode,  // 孤立节点：不被任何路径/关系引用，且自身没有标签
    DuplicateNode, // 重复节点：坐标高度重合但 id 不同的一组节点
};

struct TopologyIssue {
    IssueType type = IssueType::DanglingEdge;
    // 主要素 id：悬挂边为路径 id；节点类为节点 id（重复节点取组内最小 id）
    qint64 id = 0;
    // 关联要素 id：悬挂边为全部悬挂端点；重复节点为同组其余节点
    QVector<qint64> relatedIds;
    // 报告位置：节点类取节点自身坐标；悬挂边取「确认断链」的那个悬挂端点，
    // 两端都不是断链时退回第一个悬挂端点——标记该落在真正断开的地方
    double lon = 0.0;
    double lat = 0.0;
    // 人读描述（道路等级、端点个数、组内节点数等），直接进报告与 CSV
    QString detail;
    // 仅悬挂边使用。false 表示「待确认」：该端点周边没有其他道路，符合合法
    // 尽头路的特征（乡村路网里占绝大多数），报出来是为了可查，而不是断言
    // 它是错误。true 表示端点附近明明有别的路径却没接上，属于真正的断链。
    bool confirmed = true;
};

struct TopologyOptions {
    // 允许只跑其中一项或两项。三项都打开时共用一次遍历，比分三次跑便宜得多
    bool dangling = true;
    bool isolated = true;
    bool duplicate = true;
    // 重复节点的距离阈值（米）。0.5 m 是 OSM 社区判定「同一位置的重复节点」
    // 的常用量级：再大就会开始把立交桥上下层、密集路口误判为一体
    double duplicateToleranceMeters = 0.5;
    // 悬挂边的邻域复核半径（米）。端点在此半径内存在其他路径的线段即判为
    // 确认悬挂；置 0 表示跳过复核，此时全部结果按「待确认」给出
    double danglingNearbyMeters = 15.0;
    // 每类问题保存的明细条数上限。只影响明细列表，不影响计数
    int maxIssuesPerType = 20000;
};

struct TopologyReport {
    QVector<TopologyIssue> dangling;
    QVector<TopologyIssue> isolated;
    QVector<TopologyIssue> duplicates;

    // 全量计数：与上面三个明细列表的长度无关（明细可能被截断）
    qint64 danglingCount = 0;
    // 悬挂边里 confirmed 为 true 的条数，同样不受明细截断影响。真断链与合法
    // 尽头路的比例是质检报告最想看的数字之一，必须按全量统计
    qint64 danglingConfirmedCount = 0;
    qint64 isolatedCount = 0;
    qint64 duplicateGroupCount = 0; // 重复「组」数
    qint64 duplicateNodeCount = 0;  // 重复组涉及的节点总数

    // 扫描规模，供报告与界面显示
    qint64 scannedNodes = 0;
    qint64 scannedWays = 0;
    qint64 scannedRelations = 0;

    double elapsedMs = 0.0;
    // 任一类的明细被截断。计数仍然准确，只是明细不完整——界面据此提示用户
    // 「要完整清单请用命令行的 --topology-csv」
    bool truncated = false;
    // 问题点的地理范围：源文件自身没有 bounds 时，地图画布可用它兜底
    Bounds issuesBounds;
    // 非空表示检查未完成：汇总模式的数据、被取消等
    QString error;

    bool ok() const { return error.isEmpty(); }
    qint64 issueCount() const
    {
        return danglingCount + isolatedCount + duplicateGroupCount;
    }

    const QVector<TopologyIssue> &issues(IssueType type) const
    {
        switch (type) {
        case IssueType::DanglingEdge:
            return dangling;
        case IssueType::IsolatedNode:
            return isolated;
        case IssueType::DuplicateNode:
            return duplicates;
        }
        static const QVector<TopologyIssue> empty;
        return empty;
    }

    qint64 count(IssueType type) const
    {
        switch (type) {
        case IssueType::DanglingEdge:
            return danglingCount;
        case IssueType::IsolatedNode:
            return isolatedCount;
        case IssueType::DuplicateNode:
            return duplicateGroupCount;
        }
        return 0;
    }
};

// 执行拓扑检查。progress 回调形如 xmlparser 的进度回调；cancel 指向的原子标志
// 置位后尽快返回，此时 error 为「检查已取消」。
TopologyReport checkTopology(const OsmData &data, const TopologyOptions &options = {},
                             std::function<void(double)> progress = {},
                             std::atomic_bool *cancel = nullptr);

// 把问题清单写成 CSV：UTF-8 BOM 开头，Excel 双击打开不乱码；每个字段都加引号，
// 说明文字里的逗号不会破坏列。注意只写出报告里保存的明细（可能已被截断），
// 完整计数请读 TopologyReport 的 *Count 字段。
bool writeIssueCsv(const TopologyReport &report, QIODevice &out, QString *error = nullptr);

} // namespace qa
} // namespace osm
