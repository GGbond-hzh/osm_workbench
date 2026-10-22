// ============================================================================
// topologycheck.cpp —— 三个拓扑检查项的实现
// 所属：src/core/qa（osm_core 静态库）
//
// 作用：检测悬挂边、孤立节点、重复节点，产出问题明细与全量计数。
// 思路：一次遍历 ways 建立三样东西——排序后的「节点被引用表」、每条路径的
//       端点表、以及供邻域复核用的线段网格索引；随后依次做端点引用计数判定
//       （悬挂边）、节点引用判定（孤立节点）、空间分桶 + 并查集（重复节点）。
//       为什么用「排序数组」而不是 QHash 计数节点被引用次数：省级数据里被
//       引用的节点有几千万个，QHash<qint64,int> 的每项开销约 32 字节、总量
//       2~3 GB；同样的数据排序后只占 8 字节/项，且二分查找即可得到引用次数。
//       为什么三个检查都做「邻域」而不是两两比较：两两比较是 O(n²)，百万级
//       路径会直接卡死；分桶后每项只看邻近的几格，整体近似线性。
//       明细的截断不是「先到先得」而是「只留 id 最小的前 N 条」（IssueCollector）：
//       QHash 的遍历顺序不确定，Qt 的哈希种子还每个进程都换一次，先到先得会让
//       同一份数据两次运行给出不同的报告，那样的质检结果是没法验收的。
// 调用：osm_cli 的 --topology / --topology-csv，以及 app 侧 TopologyWorker。
// ============================================================================

#include "algo/qa/topologycheck.h"

#include "data/osm/element.h"

#include <QElapsedTimer>
#include <QHash>
#include <QIODevice>
#include <QSet>
#include <QStringList>
#include <QTextStream>

#include <algorithm>
#include <cmath>
#include <utility>

namespace osm {
namespace qa {

namespace {

constexpr double kPi = 3.14159265358979323846;
// 每度纬度对应的米数（WGS84 平均值）。本项目只用它做「是否在若干米之内」的
// 近似判定，不用于坐标转换，因此不引入椭球公式
constexpr double kMetersPerDegreeLat = 111320.0;
// 重复节点分桶的格边长下限（度）：1e-4° ≈ 11 m，远大于默认 0.5 m 阈值
constexpr double kMinDuplicateCell = 1e-4;
// 悬挂边邻域索引的格边长下限（度）：0.005° ≈ 556 m。格子刻意取得比半径大很多，
// 这样同一片区域只需少数几个格子，索引本身的内存与查询次数都小
constexpr double kMinNearbyCell = 0.005;
// 单条线段最多登记进多少个格子；超出者（跨度极大的病态线段）只登记端点与中点
constexpr qint64 kMaxCellsPerSegment = 64;
// 热循环里每隔多少次迭代检查一次取消标志与进度
constexpr int kCheckInterval = 1 << 16;

double metersPerDegreeLon(double lat)
{
    // 极区 cos 趋近 0，给一个下限避免除零；真实数据不会出现
    return kMetersPerDegreeLat * std::max(std::cos(lat * kPi / 180.0), 1e-6);
}

// 两点间的平方距离（米²），以两点平均纬度为基准做局部平面近似
double squaredMeters(double lon1, double lat1, double lon2, double lat2)
{
    const double dx = (lon1 - lon2) * metersPerDegreeLon((lat1 + lat2) * 0.5);
    const double dy = (lat1 - lat2) * kMetersPerDegreeLat;
    return dx * dx + dy * dy;
}

// 点到线段的平方距离（米²）。以点所在纬度为基准换算成局部米坐标，再做标准
// 的「投影到线段、参数夹到 [0,1]」计算。线段退化为一点时按点距处理
double squaredMetersToSegment(double px, double py, double ax, double ay, double bx, double by)
{
    const double sx = metersPerDegreeLon(py);
    const double x1 = (ax - px) * sx;
    const double y1 = (ay - py) * kMetersPerDegreeLat;
    const double x2 = (bx - px) * sx;
    const double y2 = (by - py) * kMetersPerDegreeLat;
    const double dx = x2 - x1;
    const double dy = y2 - y1;
    const double length2 = dx * dx + dy * dy;
    double t = 0.0;
    if (length2 > 0.0) {
        t = -(x1 * dx + y1 * dy) / length2;
        t = std::min(1.0, std::max(0.0, t));
    }
    const double cx = x1 + t * dx;
    const double cy = y1 + t * dy;
    return cx * cx + cy * cy;
}

// 量化到网格下标。必须用 floor 而不是整型截断：经度有负值，截断会让 -0.5 与
// 0.5 落进同一格（C++ 的整型转换向零取整），跨格比较就会漏判
qint64 cellIndex(double value, double cellSize)
{
    return static_cast<qint64>(std::floor(value / cellSize));
}

// 把二维网格下标压成一个键。两个下标各占 32 位，用无符号位模式拼接：经纬度
// 量化后的下标绝对值远小于 2^31，取模后不会互相干扰
quint64 cellKey(qint64 ix, qint64 iy)
{
    return (static_cast<quint64>(static_cast<quint32>(ix)) << 32)
           | static_cast<quint64>(static_cast<quint32>(iy));
}

// 路径的两个端点（仅非闭合、节点数 ≥ 2 的路径才登记）
struct WayEnds {
    qint64 wayId = 0;
    qint64 a = 0;
    qint64 b = 0;
};

// 线段：一条路径里相邻两个节点的引用，另带所属路径 id 供查询时排除自身
struct SegmentRef {
    qint64 wayId = 0;
    const Node *a = nullptr;
    const Node *b = nullptr;
};

// refs 已排序；返回 id 在其中出现的次数
qint64 referenceCount(const QVector<qint64> &sorted, qint64 id)
{
    const auto lo = std::lower_bound(sorted.cbegin(), sorted.cend(), id);
    if (lo == sorted.cend() || *lo != id)
        return 0;
    const auto hi = std::upper_bound(lo, sorted.cend(), id);
    return hi - lo;
}

bool isReferenced(const QVector<qint64> &sorted, qint64 id)
{
    const auto it = std::lower_bound(sorted.cbegin(), sorted.cend(), id);
    return it != sorted.cend() && *it == id;
}

QString issueTypeName(IssueType type)
{
    switch (type) {
    case IssueType::DanglingEdge:
        return QStringLiteral("悬挂边");
    case IssueType::IsolatedNode:
        return QStringLiteral("孤立节点");
    case IssueType::DuplicateNode:
        return QStringLiteral("重复节点");
    }
    return QStringLiteral("未知");
}

// 逐段推进的进度回调：保证单调不回退（调用方拿到的进度条不会来回跳）
class Progress
{
public:
    explicit Progress(std::function<void(double)> callback)
        : m_callback(std::move(callback))
    {
    }

    void set(double value)
    {
        if (value <= m_value)
            return;
        m_value = value;
        if (m_callback)
            m_callback(m_value);
    }

private:
    std::function<void(double)> m_callback;
    double m_value = 0.0;
};

// 明细收集器：内存有界地「只保留 id 最小的前 N 条」。
// 为什么不是「先全量收集、排序后再截断」：省级数据里单个检查项的问题动辄几十
// 万条（每条还带一个 relatedIds 向量），全量留在内存里恰恰是 maxIssuesPerType
// 要避免的事。
// 为什么不是「先到先得、满了就丢」：那样留下哪几条取决于 QHash 的遍历顺序，
// 而 Qt 的哈希种子每个进程都不同，同一份数据两次运行会给出不同的明细——质检
// 报告必须可复现。
// 折中办法是用一个按 id 比较的最大堆盯住「当前保留里最差的那条」：堆顶 id 比
// 新条目大就顶掉它。内存仍只有 N 条，而结果与遍历顺序无关。
class IssueCollector
{
public:
    explicit IssueCollector(int limit)
        : m_limit(std::max(0, limit))
    {
    }

    void add(TopologyIssue issue)
    {
        // 注意比较方向：堆顶是「按比较器最大」的元素，而我们要盯住的是 id 最大的
        // 那条，所以比较器得是「id 更小」而不是「id 更大」
        const auto byId = [this](int a, int b) {
            return m_issues.at(a).id < m_issues.at(b).id;
        };
        if (m_limit == 0) {
            m_truncated = true;
            return;
        }
        if (m_issues.size() < m_limit) {
            m_issues.append(std::move(issue));
            m_heap.append(m_issues.size() - 1);
            std::push_heap(m_heap.begin(), m_heap.end(), byId);
            return;
        }
        // 已满：明细不完整，无论这一条最终留不留都要标记
        m_truncated = true;
        const int worst = m_heap.first();
        if (issue.id >= m_issues.at(worst).id)
            return;
        m_issues[worst] = std::move(issue);
        // 堆顶的 id 变小了：先把它挪到末尾，再当作新元素重新插入，即可恢复堆序
        std::pop_heap(m_heap.begin(), m_heap.end(), byId);
        std::push_heap(m_heap.begin(), m_heap.end(), byId);
    }

    QVector<TopologyIssue> take()
    {
        std::sort(m_issues.begin(), m_issues.end(),
                  [](const TopologyIssue &a, const TopologyIssue &b) { return a.id < b.id; });
        m_heap.clear();
        return std::move(m_issues);
    }

    bool truncated() const { return m_truncated; }

private:
    int m_limit;
    bool m_truncated = false;
    QVector<TopologyIssue> m_issues; // 未排序；按 id 排序发生在 take()
    QVector<int> m_heap;             // m_issues 的下标，按 id 构成最大堆
};

} // namespace

TopologyReport checkTopology(const OsmData &data, const TopologyOptions &options,
                             std::function<void(double)> progress, std::atomic_bool *cancel)
{
    TopologyReport report;
    QElapsedTimer timer;
    timer.start();

    // 汇总模式的数据只剩计数，没有任何要素可供检查。这里必须显式拒绝：若直接
    // 往下走，遍历空容器会得到「零问题」的结论，界面上看起来一切正常，实际上
    // 什么都没查——这种假阴性比报错危险得多
    if (data.summaryOnly) {
        report.error = QStringLiteral("数据处于汇总模式，不含完整要素，无法进行拓扑检查");
        report.elapsedMs = timer.elapsed();
        return report;
    }

    Progress tick(progress);
    const auto cancelled = [cancel] {
        return cancel && cancel->load(std::memory_order_relaxed);
    };
    const auto stop = [&report, &timer](const QString &reason) {
        report.error = reason;
        report.elapsedMs = timer.elapsed();
        return report;
    };

    report.scannedNodes = data.nodes.size();
    report.scannedWays = data.ways.size();
    report.scannedRelations = data.relations.size();

    const bool needDangling = options.dangling;
    const bool needIsolated = options.isolated;
    const bool needDuplicate = options.duplicate;
    const bool needNearby = needDangling && options.danglingNearbyMeters > 0.0;

    // 三类明细各自的收集器（见 IssueCollector）。提前声明是因为收尾时要读它们的
    // truncated()——某一项没跑时它自然保持 false
    IssueCollector danglingIssues(options.maxIssuesPerType);
    IssueCollector isolatedIssues(options.maxIssuesPerType);
    IssueCollector duplicateIssues(options.maxIssuesPerType);

    if (!needDangling && !needIsolated && !needDuplicate) {
        report.elapsedMs = timer.elapsed();
        tick.set(1.0);
        return report;
    }

    // ------------------------------------------------------------------------
    // 阶段 1（0 → 0.35）：一次遍历 ways，取齐三项各自的输入
    // ------------------------------------------------------------------------
    QVector<qint64> references;   // 被路径引用的全部节点 id，排序后即引用次数表
    QVector<WayEnds> wayEnds;     // 待判定端点的路径
    QVector<SegmentRef> segments; // 全部线段（扁平存储，网格里只放下标）
    QHash<quint64, QVector<quint32>> segmentGrid;
    const double nearbyCell = std::max(options.danglingNearbyMeters / kMetersPerDegreeLat,
                                       kMinNearbyCell);

    if (needDangling || needIsolated) {
        references.reserve(data.nodes.size());
        int counter = 0;
        for (auto it = data.ways.constBegin(); it != data.ways.constEnd(); ++it) {
            // 取消标志每次迭代都查：它只是一次 relaxed 原子读，比循环体本身便宜
            // 得多；需要限流的只是进度回调（调用方会去刷界面）
            if (cancelled())
                return stop(QStringLiteral("检查已取消"));
            if ((++counter % kCheckInterval) == 0)
                tick.set(0.35 * double(counter) / std::max<qint64>(1, data.ways.size()));
            const Way &way = it.value();
            for (qint64 nodeId : way.nodeIds)
                references.append(nodeId);

            // 悬挂边：只考虑真正构成一条边的路径。闭合路径（首尾同节点）没有
            // 端点，节点数不足 2 的路径连线段都没有，两者都不该参与判定
            if (needDangling && way.nodeIds.size() >= 2
                && way.nodeIds.first() != way.nodeIds.last()) {
                wayEnds.append({ way.id, way.nodeIds.first(), way.nodeIds.last() });
            }

            // 邻域索引：以相邻节点对为单位登记线段（不是整条路径），这样每条
            // 线段都很短，一条路径无论多长都不会撑大单个格子
            if (needNearby) {
                for (int i = 0; i + 1 < way.nodeIds.size(); ++i) {
                    const auto ia = data.nodes.constFind(way.nodeIds.at(i));
                    const auto ib = data.nodes.constFind(way.nodeIds.at(i + 1));
                    // 引用了不存在的节点（PBF 里偶有出现）就没有坐标，跳过
                    if (ia == data.nodes.constEnd() || ib == data.nodes.constEnd())
                        continue;
                    const Node &na = *ia;
                    const Node &nb = *ib;
                    const quint32 ordinal = static_cast<quint32>(segments.size());
                    segments.append({ way.id, &na, &nb });

                    const qint64 ix0 = cellIndex(std::min(na.lon, nb.lon), nearbyCell);
                    const qint64 ix1 = cellIndex(std::max(na.lon, nb.lon), nearbyCell);
                    const qint64 iy0 = cellIndex(std::min(na.lat, nb.lat), nearbyCell);
                    const qint64 iy1 = cellIndex(std::max(na.lat, nb.lat), nearbyCell);
                    if ((ix1 - ix0 + 1) * (iy1 - iy0 + 1) <= kMaxCellsPerSegment) {
                        for (qint64 ix = ix0; ix <= ix1; ++ix) {
                            for (qint64 iy = iy0; iy <= iy1; ++iy)
                                segmentGrid[cellKey(ix, iy)].append(ordinal);
                        }
                    } else {
                        // 跨度极大的病态线段：只登记两端点与中点所在格，避免单条
                        // 线段就写出几十万个格子。真实 OSM 数据里相邻节点间距
                        // 通常是几米到几十米，这条分支几乎不会走到
                        const double midLon = (na.lon + nb.lon) * 0.5;
                        const double midLat = (na.lat + nb.lat) * 0.5;
                        segmentGrid[cellKey(cellIndex(na.lon, nearbyCell),
                                            cellIndex(na.lat, nearbyCell))]
                            .append(ordinal);
                        segmentGrid[cellKey(cellIndex(nb.lon, nearbyCell),
                                            cellIndex(nb.lat, nearbyCell))]
                            .append(ordinal);
                        segmentGrid[cellKey(cellIndex(midLon, nearbyCell),
                                            cellIndex(midLat, nearbyCell))]
                            .append(ordinal);
                    }
                }
            }
        }
        tick.set(0.35);
        std::sort(references.begin(), references.end());
    }

    // 关系引用的节点。孤立节点的判定若只算路径引用，会把「被关系引用的节点」
    // 误报成孤立节点，因此这里另行收集（不能并进 references：那会让同时被
    // 路径与关系引用的节点引用次数变成 2，悬挂端点的判定就失效了）
    QSet<qint64> relationNodeRefs;
    if (needIsolated) {
        for (auto it = data.relations.constBegin(); it != data.relations.constEnd(); ++it) {
            for (const RelationMember &member : it.value().members) {
                if (member.type == RelationMember::Type::Node)
                    relationNodeRefs.insert(member.ref);
            }
        }
    }

    // ------------------------------------------------------------------------
    // 阶段 2（0.35 → 0.60）：悬挂边
    // ------------------------------------------------------------------------
    if (needDangling) {
        const double radius2 = options.danglingNearbyMeters * options.danglingNearbyMeters;
        const int total = wayEnds.size();
        for (int i = 0; i < total; ++i) {
            if (cancelled())
                return stop(QStringLiteral("检查已取消"));
            if ((i % kCheckInterval) == 0)
                tick.set(0.35 + 0.25 * double(i) / std::max(1, total));
            const WayEnds &ends = wayEnds.at(i);
            // 端点被引用的次数为 1，说明只有本路径用到它，即没有与别的路径接上
            const bool danglingA = referenceCount(references, ends.a) == 1;
            const bool danglingB = referenceCount(references, ends.b) == 1;
            if (!danglingA && !danglingB)
                continue;

            const auto itA = data.nodes.constFind(danglingA ? ends.a : ends.b);
            if (itA == data.nodes.constEnd())
                continue;
            const Node &firstEnd = *itA;
            TopologyIssue issue;
            issue.type = IssueType::DanglingEdge;
            issue.id = ends.wayId;
            if (danglingA)
                issue.relatedIds.append(ends.a);
            if (danglingB)
                issue.relatedIds.append(ends.b);

            // 二级判定：端点附近是否还有别的道路。有 → 真的没接上（断链）；
            // 没有 → 符合合法尽头路的特征，降级为「待确认」而不是断言错误
            const auto hasOtherRoadNear = [&](const Node &endNode) {
                const double dLat = options.danglingNearbyMeters / kMetersPerDegreeLat;
                const double dLon =
                    options.danglingNearbyMeters / metersPerDegreeLon(endNode.lat);
                const qint64 ix0 = cellIndex(endNode.lon - dLon, nearbyCell);
                const qint64 ix1 = cellIndex(endNode.lon + dLon, nearbyCell);
                const qint64 iy0 = cellIndex(endNode.lat - dLat, nearbyCell);
                const qint64 iy1 = cellIndex(endNode.lat + dLat, nearbyCell);
                for (qint64 ix = ix0; ix <= ix1; ++ix) {
                    for (qint64 iy = iy0; iy <= iy1; ++iy) {
                        const auto cell = segmentGrid.constFind(cellKey(ix, iy));
                        if (cell == segmentGrid.constEnd())
                            continue;
                        for (quint32 ordinal : *cell) {
                            const SegmentRef &seg = segments.at(ordinal);
                            if (seg.wayId == ends.wayId)
                                continue; // 自己不算「别的道路」
                            // Node storage is immutable throughout this check.
                            const auto &a = *seg.a; const auto &b = *seg.b;
                            if (endNode.lon < std::min(a.lon, b.lon) - dLon || endNode.lon > std::max(a.lon, b.lon) + dLon ||
                                endNode.lat < std::min(a.lat, b.lat) - dLat || endNode.lat > std::max(a.lat, b.lat) + dLat) continue;
                            if (squaredMetersToSegment(endNode.lon, endNode.lat, a.lon, a.lat, b.lon, b.lat) <= radius2)
                                return true;
                        }
                    }
                }
                return false;
            };

            // 两端都悬挂时两个端点都要复核：只查第一个的话，「一头是合法尽头路、
            // 另一头才是真断链」的路径会被整条降级成待确认，真正的断链就被漏掉了
            const Node *position = &firstEnd;
            bool nearbyOtherRoad = false;
            if (needNearby) {
                for (qint64 endId : issue.relatedIds) {
                    const auto it = data.nodes.constFind(endId);
                    if (it == data.nodes.constEnd())
                        continue;
                    if (hasOtherRoadNear(*it)) {
                        nearbyOtherRoad = true;
                        position = &(*it); // 标记落在真正断开的那个端点上
                        break;
                    }
                }
            }
            issue.confirmed = nearbyOtherRoad;
            issue.lon = position->lon;
            issue.lat = position->lat;

            // 用 constFind 而不是 value()：value() 会按值返回整个 Way，把它的
            // 节点引用表与标签表整份深拷贝一遍，在几十万条悬挂边上白白翻倍
            const QString highway = [&data, &ends] {
                const auto way = data.ways.constFind(ends.wayId);
                if (way == data.ways.constEnd())
                    return QString();
                for (const Tag &tag : way->tags) {
                    if (tag.key == QLatin1String("highway"))
                        return tag.value;
                }
                return QString();
            }();
            issue.detail = QStringLiteral("路径 %1 有 %2 个悬挂端点%3%4，%5")
                               .arg(ends.wayId)
                               .arg(issue.relatedIds.size())
                               .arg(highway.isEmpty()
                                        ? QString()
                                        : QStringLiteral("，道路等级 %1").arg(highway))
                               .arg(nearbyOtherRoad ? QStringLiteral("，附近存在其他道路")
                                                    : QStringLiteral("，附近无其他道路"))
                               .arg(nearbyOtherRoad ? QStringLiteral("判为断链")
                                                    : QStringLiteral("疑为合法尽头路，待确认"));

            ++report.danglingCount;
            if (nearbyOtherRoad)
                ++report.danglingConfirmedCount;
            if (issue.lon < report.issuesBounds.minLon || !report.issuesBounds.valid)
                report.issuesBounds.minLon = issue.lon;
            if (issue.lon > report.issuesBounds.maxLon || !report.issuesBounds.valid)
                report.issuesBounds.maxLon = issue.lon;
            if (issue.lat < report.issuesBounds.minLat || !report.issuesBounds.valid)
                report.issuesBounds.minLat = issue.lat;
            if (issue.lat > report.issuesBounds.maxLat || !report.issuesBounds.valid)
                report.issuesBounds.maxLat = issue.lat;
            report.issuesBounds.valid = true;

            danglingIssues.add(issue);
        }
        report.dangling = danglingIssues.take();
        tick.set(0.60);
        // 线段索引只在上一阶段用得到，而它恰恰是整份实现里最占内存的结构
        //（省级数据下几千万条线段）。后面的重复节点检测还要再开一套分桶，
        // 这里显式释放，避免两套索引的峰值叠加
        segments.clear();
        segments.squeeze();
        segmentGrid.clear();
        segmentGrid.squeeze();
    }

    // ------------------------------------------------------------------------
    // 阶段 3（0.60 → 0.75）：孤立节点
    // ------------------------------------------------------------------------
    if (needIsolated) {
        int counter = 0;
        for (auto it = data.nodes.constBegin(); it != data.nodes.constEnd(); ++it) {
            if (cancelled())
                return stop(QStringLiteral("检查已取消"));
            if ((++counter % kCheckInterval) == 0)
                tick.set(0.60 + 0.15 * double(counter)
                         / std::max<qint64>(1, data.nodes.size()));
            const Node &node = it.value();
            // 带标签的游离节点是合法 POI（如 amenity=bench），只在报告里剔除；
            // 真正的问题是「既没被任何路径/关系引用、又没有任何标签」的垃圾节点
            if (!node.tags.isEmpty())
                continue;
            if (isReferenced(references, node.id) || relationNodeRefs.contains(node.id))
                continue;

            TopologyIssue issue;
            issue.type = IssueType::IsolatedNode;
            issue.id = node.id;
            issue.lon = node.lon;
            issue.lat = node.lat;
            // 措辞刻意压到 6 个字：面板的「说明」列是最后那列弹性列，实测在默认
            // 停靠宽度下只放得下约 6 个汉字，长句会被省略成「节点 20 不属于…」。
            // id 已单独占一列（表格与 CSV 都有），说明里再复述一遍只是浪费宽度
            issue.detail = QStringLiteral("无引用无标签");

            ++report.isolatedCount;
            isolatedIssues.add(issue);
        }
        report.isolated = isolatedIssues.take();
        tick.set(0.75);
    }

    // ------------------------------------------------------------------------
    // 阶段 4（0.75 → 1.0）：重复节点
    // ------------------------------------------------------------------------
    if (needDuplicate) {
        const double tolerance = options.duplicateToleranceMeters;
        const double tolerance2 = tolerance * tolerance;
        // 格边长取阈值的 4 倍：阈值内的两点至多相隔一格，查 3×3 邻格必定覆盖。
        // 4 倍余量是为了抵消经度方向按 cos(lat) 收窄的影响（纬度 75° 以内都够）
        const double cell = std::max(tolerance * 4.0 / kMetersPerDegreeLat,
                                     kMinDuplicateCell);
        QHash<quint64, QVector<const Node *>> buckets;
        // 并查集（按节点 id 作键，只在真的发现重复时才建条目）。用并查集而不是
        // 两两记录：A≈B、B≈C 时 A 与 C 可能超出阈值，只有并查集能把它们归成
        // 同一组，否则同一处重复会被拆成多条问题
        QHash<qint64, qint64> parent;

        const auto findRoot = [&parent](qint64 id) {
            qint64 root = id;
            while (true) {
                const auto it = parent.constFind(root);
                if (it == parent.constEnd() || *it == root)
                    break;
                root = *it;
            }
            // 路径压缩：把沿途节点直接挂到根上，后续查询近似 O(1)
            qint64 current = id;
            while (true) {
                const auto it = parent.constFind(current);
                if (it == parent.constEnd() || *it == root)
                    break;
                const qint64 next = *it;
                parent.insert(current, root);
                current = next;
            }
            return root;
        };
        // 合并时始终把较小的 id 作为根，这样组的代表元天然就是组内最小 id，
        // 分组结果与遍历顺序无关
        const auto unite = [&parent, &findRoot](qint64 a, qint64 b) {
            if (!parent.contains(a))
                parent.insert(a, a);
            if (!parent.contains(b))
                parent.insert(b, b);
            const qint64 rootA = findRoot(a);
            const qint64 rootB = findRoot(b);
            if (rootA == rootB)
                return;
            if (rootA < rootB)
                parent.insert(rootB, rootA);
            else
                parent.insert(rootA, rootB);
        };

        int counter = 0;
        for (auto it = data.nodes.constBegin(); it != data.nodes.constEnd(); ++it) {
            if (cancelled())
                return stop(QStringLiteral("检查已取消"));
            if ((++counter % kCheckInterval) == 0)
                tick.set(0.75 + 0.25 * double(counter)
                         / std::max<qint64>(1, data.nodes.size()));
            const Node &node = it.value();
            const qint64 ix = cellIndex(node.lon, cell);
            const qint64 iy = cellIndex(node.lat, cell);
            const double deltaLat = std::abs(tolerance) / kMetersPerDegreeLat + 1e-12;
            const double deltaLon = std::abs(tolerance) / metersPerDegreeLon(std::min(90.0, std::abs(node.lat) + deltaLat)) + 1e-12;
            const qint64 left = std::max(ix - 1, cellIndex(node.lon - deltaLon, cell));
            const qint64 right = std::min(ix + 1, cellIndex(node.lon + deltaLon, cell));
            const qint64 top = std::max(iy - 1, cellIndex(node.lat - deltaLat, cell));
            const qint64 bottom = std::min(iy + 1, cellIndex(node.lat + deltaLat, cell));
            // 只与已入桶的节点比较，因此每一对只被比较一次
            for (qint64 x = left; x <= right; ++x) {
                for (qint64 y = top; y <= bottom; ++y) {
                    const auto bucket = buckets.constFind(cellKey(x, y));
                    if (bucket == buckets.constEnd())
                        continue;
                    for (const Node *other : *bucket) {
                        if (std::abs(node.lat - other->lat) * kMetersPerDegreeLat > std::abs(tolerance) + 1e-9) continue;
                        if (squaredMeters(node.lon, node.lat, other->lon, other->lat)
                            <= tolerance2) {
                            unite(node.id, other->id);
                        }
                    }
                }
            }
            buckets[cellKey(ix, iy)].append(&node);
        }

        // 按根归组。只有发生过合并的节点才会出现在 parent 里，所以这里遍历到的
        // 每个根都代表一个至少含 2 个节点的重复组。
        // 先把键抄进数组再归组：findRoot 会做路径压缩（写 parent），在遍历
        // parent 的过程中写它会触发 rehash 并使迭代器失效
        QHash<qint64, QVector<qint64>> groups;
        {
            QVector<qint64> members;
            members.reserve(parent.size());
            for (auto it = parent.constBegin(); it != parent.constEnd(); ++it)
                members.append(it.key());
            for (qint64 id : members)
                groups[findRoot(id)].append(id);
        }

        report.duplicateGroupCount = groups.size();
        report.duplicateNodeCount = parent.size();

        QVector<qint64> roots;
        roots.reserve(groups.size());
        for (auto it = groups.constBegin(); it != groups.constEnd(); ++it)
            roots.append(it.key());
        std::sort(roots.begin(), roots.end()); // 报告次序可复现

        for (qint64 root : roots) {
            QVector<qint64> members = groups.value(root);
            std::sort(members.begin(), members.end());

            TopologyIssue issue;
            issue.type = IssueType::DuplicateNode;
            issue.id = members.first();
            for (int i = 1; i < members.size(); ++i)
                issue.relatedIds.append(members.at(i));
            const auto node = data.nodes.constFind(issue.id);
            if (node != data.nodes.constEnd()) {
                issue.lon = node->lon;
                issue.lat = node->lat;
            }
            issue.detail = QStringLiteral("%1 个节点坐标重合于同一位置（阈值 %2 米）")
                               .arg(members.size())
                               .arg(tolerance);

            if (issue.lon < report.issuesBounds.minLon || !report.issuesBounds.valid)
                report.issuesBounds.minLon = issue.lon;
            if (issue.lon > report.issuesBounds.maxLon || !report.issuesBounds.valid)
                report.issuesBounds.maxLon = issue.lon;
            if (issue.lat < report.issuesBounds.minLat || !report.issuesBounds.valid)
                report.issuesBounds.minLat = issue.lat;
            if (issue.lat > report.issuesBounds.maxLat || !report.issuesBounds.valid)
                report.issuesBounds.maxLat = issue.lat;
            report.issuesBounds.valid = true;

            duplicateIssues.add(issue);
        }
        report.duplicates = duplicateIssues.take();
    }

    report.truncated = danglingIssues.truncated() || isolatedIssues.truncated()
                       || duplicateIssues.truncated();

    // 三个明细列表都已由 IssueCollector::take() 按 id 升序排好：既能给调用方一个
    // 与 QHash 遍历顺序无关的稳定次序，也保证截断时留下来的确实是 id 最小的那些
    report.elapsedMs = timer.elapsed();
    tick.set(1.0);
    return report;
}

bool writeIssueCsv(const TopologyReport &report, QIODevice &out, QString *error)
{
    if (!out.isWritable()) {
        if (error)
            *error = QStringLiteral("输出设备不可写");
        return false;
    }

    // UTF-8 BOM：不加的话 Excel 会按本地代码页解释，中文列名与说明全是乱码
    out.write("\xEF\xBB\xBF", 3);
    QTextStream stream(&out);
    stream.setEncoding(QStringConverter::Utf8);

    // 所有字段一律加引号并转义内部引号：说明文字里有逗号（如「道路等级 residential」）
    const auto field = [](const QString &text) {
        QString escaped = text;
        escaped.replace(QLatin1Char('"'), QLatin1String("\"\""));
        return QLatin1Char('"') + escaped + QLatin1Char('"');
    };
    const auto row = [&stream, &field](const QStringList &cells) {
        for (int i = 0; i < cells.size(); ++i) {
            if (i > 0)
                stream << ',';
            stream << field(cells.at(i));
        }
        stream << '\n';
    };

    row({ QStringLiteral("类型"), QStringLiteral("主要素ID"), QStringLiteral("关联要素ID"),
          QStringLiteral("经度"), QStringLiteral("纬度"), QStringLiteral("判定"),
          QStringLiteral("说明") });

    // 多个关联 id 用分隔符隔开而不是空格：空格会让「10 11」这种内容分不清是一
    // 个还是两个 id。字段本身带引号，所以分隔符用逗号也不会破坏列
    const QLatin1Char idSeparator(',');

    const auto writeIssues = [&](const QVector<TopologyIssue> &issues) {
        for (const TopologyIssue &issue : issues) {
            QStringList relatedIds;
            for (qint64 id : issue.relatedIds)
                relatedIds.append(QString::number(id));
            QString verdict;
            if (issue.type == IssueType::DanglingEdge)
                verdict = issue.confirmed ? QStringLiteral("确认断链") : QStringLiteral("待确认");
            row({ issueTypeName(issue.type),
                  QString::number(issue.id),
                  relatedIds.join(idSeparator),
                  QString::number(issue.lon, 'f', 7),
                  QString::number(issue.lat, 'f', 7),
                  verdict,
                  issue.detail });
        }
    };
    writeIssues(report.dangling);
    writeIssues(report.isolated);
    writeIssues(report.duplicates);

    stream.flush();
    if (out.errorString() != QLatin1String("Unknown error")) {
        if (error)
            *error = out.errorString();
        return false;
    }
    return true;
}

} // namespace qa
} // namespace osm
