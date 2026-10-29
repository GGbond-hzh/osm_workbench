// ============================================================================
// topologyclean.cpp —— 拓扑问题自动清洗的实现
// 所属：src/core/algo/cleaner（osm_core 静态库）
//
// 作用：按「合并重复节点 → 吸附确认断链的悬挂端点 → 清扫孤立节点」的顺序修复
//       osm::qa::checkTopology 报出的三类问题，产出清洗后的数据与修复统计。
// 思路：逐类实现都要避免两件事——「按组/按边扫全表」的平方级复杂度，以及
//       「一处失败留下半改数据」。前者的对策分别是：重复节点先建「节点 → 路径」
//       反向索引（只登记重复组涉及的节点）；悬挂端点用一张线段网格把邻域查询
//       从 O(n) 降到常数级。后者的对策是全程只改内部副本，出错就整份丢弃。
//       重复节点为什么先合并：路径的节点引用表变了，悬挂端点的「引用次数 = 1」
//       判定才准；孤立节点为什么最后统一扫：合并与吸附都可能让一个无标签节点
//       失去最后一个引用，只有扫在最后才能保证「清洗完真的没有孤立节点」。
//       悬挂端点吸附采用「先查询、后落地」两段式：查询阶段只读数据并把结果记成
//       计划，落地阶段按路径一次性重建引用表。这样既不必每吸一个点就重建网格，
//       也不会因为边查边改让线段索引里的坐标与数据对不上。
// 调用：CleanWorker（GUI 一键自动清洗）。
// ============================================================================

#include "algo/cleaner/topologyclean.h"

#include "data/osm/element.h"

#include <QElapsedTimer>
#include <QHash>
#include <QSet>

#include <algorithm>
#include <cmath>
#include <utility>

namespace osm {
namespace cleaner {

namespace {

constexpr double kPi = 3.14159265358979323846;
// 每度纬度对应的米数（WGS84 平均值）。只做「是否在若干米之内」的近似判定，
// 与 topologycheck.cpp 保持同一口径
constexpr double kMetersPerDegreeLat = 111320.0;
// 线段网格的格边长下限（度）：0.005° ≈ 556 m。格子取得比吸附半径大得多，
// 同一片区域只需少数几个格子，索引的内存与查询次数都小
constexpr double kMinCell = 0.005;
// 单条线段最多登记进多少个格子；跨度极大的病态线段只登记端点与中点
constexpr qint64 kMaxCellsPerSegment = 64;
// 热循环里每隔多少次迭代检查一次取消标志
constexpr int kCheckInterval = 1 << 16;
// 「并入既有顶点」半径的下限（米）。正常情况由 CleanOptions::joinVertexMeters
// 决定（与检查的重复阈值对齐），这里只兜住调用方传 0 或负值的退化配置：
// 投影点与顶点完全重合时也必须并点，否则会插出一条零长度线段
constexpr double kMinVertexJoinMeters = 0.05;

double metersPerDegreeLon(double lat)
{
    // 极区 cos 趋近 0，给一个下限避免除零；真实数据不会出现
    return kMetersPerDegreeLat * std::max(std::cos(lat * kPi / 180.0), 1e-6);
}

// 量化到网格下标。必须用 floor：经度有负值，整型截断会让 -0.5 与 0.5 落进同一格
qint64 cellIndex(double value, double cellSize)
{
    return static_cast<qint64>(std::floor(value / cellSize));
}

quint64 cellKey(qint64 ix, qint64 iy)
{
    return (static_cast<quint64>(static_cast<quint32>(ix)) << 32)
           | static_cast<quint64>(static_cast<quint32>(iy));
}

double squaredMeters(double lon1, double lat1, double lon2, double lat2)
{
    const double dx = (lon1 - lon2) * metersPerDegreeLon((lat1 + lat2) * 0.5);
    const double dy = (lat1 - lat2) * kMetersPerDegreeLat;
    return dx * dx + dy * dy;
}

// 点到线段的投影结果。坐标与距离都以「点所在纬度的局部平面」为基准近似
struct Projection {
    double t = 0.0;
    double lon = 0.0;
    double lat = 0.0;
    double distance2 = 0.0;
};

Projection projectOnSegment(double px, double py, double ax, double ay, double bx, double by)
{
    const double sx = metersPerDegreeLon(py);
    const double x1 = (ax - px) * sx;
    const double y1 = (ay - py) * kMetersPerDegreeLat;
    const double x2 = (bx - px) * sx;
    const double y2 = (by - py) * kMetersPerDegreeLat;
    const double dx = x2 - x1;
    const double dy = y2 - y1;
    const double length2 = dx * dx + dy * dy;

    Projection p;
    if (length2 > 0.0) {
        p.t = -(x1 * dx + y1 * dy) / length2;
        p.t = std::min(1.0, std::max(0.0, p.t));
    }
    const double cx = x1 + p.t * dx;
    const double cy = y1 + p.t * dy;
    p.distance2 = cx * cx + cy * cy;
    p.lon = px + cx / sx;
    p.lat = py + cy / kMetersPerDegreeLat;
    return p;
}

bool hasTag(const Way &way, QLatin1String key)
{
    for (const Tag &tag : way.tags) {
        if (tag.key == key)
            return true;
    }
    return false;
}

// 立体交叉：桥梁、隧道与分层道路。两条路在平面上挨得很近却分属不同高度时，
// 它们本来就该是断开的——这是悬挂边自动吸附最经典的误连场景
bool isStacked(const Way &way)
{
    for (const Tag &tag : way.tags) {
        if (tag.key == QLatin1String("bridge") && tag.value != QLatin1String("no"))
            return true;
        if (tag.key == QLatin1String("tunnel") && tag.value != QLatin1String("no"))
            return true;
        if (tag.key == QLatin1String("layer") && !tag.value.isEmpty()
            && tag.value != QLatin1String("0"))
            return true;
    }
    return false;
}

qint64 referenceCount(const QVector<qint64> &sorted, qint64 id)
{
    const auto lo = std::lower_bound(sorted.cbegin(), sorted.cend(), id);
    if (lo == sorted.cend() || *lo != id)
        return 0;
    return std::upper_bound(lo, sorted.cend(), id) - lo;
}

bool isReferenced(const QVector<qint64> &sorted, qint64 id)
{
    const auto it = std::lower_bound(sorted.cbegin(), sorted.cend(), id);
    return it != sorted.cend() && *it == id;
}

// 整理路径的节点引用表：折叠相邻重复引用，并判定是否已经退化。
// 返回 false 表示应当删除该路径（不足两个节点，或闭合后不足三个不同节点）。
// 只有「合并重复节点」会把一条合法路径变成这样：[A, B] 在 A、B 合并后成了
// [A, A]——零长度路径，留着会导出成空几何，还会让顶点数为 0 的要素进入渲染
bool normalizeNodeIds(Way &way)
{
    QVector<qint64> ids;
    ids.reserve(way.nodeIds.size());
    for (qint64 id : std::as_const(way.nodeIds)) {
        if (ids.isEmpty() || ids.last() != id)
            ids.append(id);
    }
    // 折叠结果先落地：相邻重复引用本身就是非法几何，即使调用方决定保留退化
    // 路径，也不该把 [A, A] 这种引用表继续写进导出文件
    way.nodeIds = std::move(ids);
    if (way.nodeIds.size() < 2)
        return false;
    if (way.nodeIds.size() > 2 && way.nodeIds.first() == way.nodeIds.last()) {
        const QSet<qint64> distinct(way.nodeIds.cbegin(), way.nodeIds.cend());
        if (distinct.size() < 3)
            return false;
    }
    return true;
}

// 单调进度：保证调用方拿到的进度条不会来回跳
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

// 线段网格。只登记「道路 + 非立体交叉」的路径：非道路（河流、围栏、建筑轮廓）
// 与立交都不该成为吸附目标。nodeIds 里的下标单独存一份，落地阶段要靠它把
// 新顶点插到正确的位置
struct SegmentRef {
    qint64 wayId = 0;
    int index = 0; // 该线段起点在所属路径 nodeIds 中的下标
    const Node *a = nullptr;
    const Node *b = nullptr;
};

struct SegmentGrid {
    double cell = kMinCell;
    QVector<SegmentRef> segments;
    QHash<quint64, QVector<quint32>> cells;

    void clear()
    {
        segments.clear();
        segments.squeeze();
        cells.clear();
        cells.squeeze();
    }
};

struct Nearest {
    bool found = false;
    double distance2 = 0.0;
    qint64 wayId = 0;
    int index = 0;
    Projection projection;
    qint64 vertexId = 0; // 投影点几乎落在该既有节点上时非 0，表示直接共用节点
};

// 把每条道路的相邻节点对登记进网格。以线段（而不是整条路径）为单位登记，
// 这样一条再长的路径也不会撑大单个格子
void buildSegmentGrid(const OsmData &data, double radiusMeters, SegmentGrid &grid,
                      std::atomic_bool *cancel, Progress &progress)
{
    grid.cell = std::max(radiusMeters / kMetersPerDegreeLat, kMinCell);
    grid.segments.reserve(data.ways.size() * 2);

    int counter = 0;
    const int total = data.ways.size();
    for (auto it = data.ways.constBegin(); it != data.ways.constEnd(); ++it) {
        if (cancel && cancel->load(std::memory_order_relaxed))
            return;
        if ((++counter % kCheckInterval) == 0)
            progress.set(0.35 + 0.20 * double(counter) / std::max(1, total));

        const Way &way = it.value();
        if (!hasTag(way, QLatin1String("highway")) || isStacked(way))
            continue;
        for (int i = 0; i + 1 < way.nodeIds.size(); ++i) {
            const auto ia = data.nodes.constFind(way.nodeIds.at(i));
            const auto ib = data.nodes.constFind(way.nodeIds.at(i + 1));
            // 引用了不存在的节点（PBF 抽取里偶有出现）就没有坐标，跳过
            if (ia == data.nodes.constEnd() || ib == data.nodes.constEnd())
                continue;
            const Node &na = *ia;
            const Node &nb = *ib;
            const quint32 ordinal = static_cast<quint32>(grid.segments.size());
            grid.segments.append({ way.id, i, &na, &nb });

            const qint64 ix0 = cellIndex(std::min(na.lon, nb.lon), grid.cell);
            const qint64 ix1 = cellIndex(std::max(na.lon, nb.lon), grid.cell);
            const qint64 iy0 = cellIndex(std::min(na.lat, nb.lat), grid.cell);
            const qint64 iy1 = cellIndex(std::max(na.lat, nb.lat), grid.cell);
            if ((ix1 - ix0 + 1) * (iy1 - iy0 + 1) <= kMaxCellsPerSegment) {
                for (qint64 ix = ix0; ix <= ix1; ++ix) {
                    for (qint64 iy = iy0; iy <= iy1; ++iy)
                        grid.cells[cellKey(ix, iy)].append(ordinal);
                }
            } else {
                const double midLon = (na.lon + nb.lon) * 0.5;
                const double midLat = (na.lat + nb.lat) * 0.5;
                grid.cells[cellKey(cellIndex(na.lon, grid.cell), cellIndex(na.lat, grid.cell))]
                    .append(ordinal);
                grid.cells[cellKey(cellIndex(nb.lon, grid.cell), cellIndex(nb.lat, grid.cell))]
                    .append(ordinal);
                grid.cells[cellKey(cellIndex(midLon, grid.cell), cellIndex(midLat, grid.cell))]
                    .append(ordinal);
            }
        }
    }
    progress.set(0.55);
}

// 在半径内找最近的「别的路径」的线段。excludeWay 是悬挂端点自己所属的路径，
// 自己不能当自己的吸附目标；立交路径已在建网格时排除。
// vertexJoinMeters 决定「投影点算不算落在既有顶点上」：落上就共用该顶点，
// 不插新点，这样吸附不会在既有顶点旁边造出一对新的重复节点
Nearest findNearest(const SegmentGrid &grid, double lon, double lat, qint64 excludeWay,
                    double radiusMeters, double vertexJoinMeters)
{
    Nearest best;
    const double radius2 = radiusMeters * radiusMeters;
    const double vertexJoin2 = vertexJoinMeters * vertexJoinMeters;
    const double dLat = radiusMeters / kMetersPerDegreeLat;
    const double dLon = radiusMeters / metersPerDegreeLon(lat);
    const qint64 ix0 = cellIndex(lon - dLon, grid.cell);
    const qint64 ix1 = cellIndex(lon + dLon, grid.cell);
    const qint64 iy0 = cellIndex(lat - dLat, grid.cell);
    const qint64 iy1 = cellIndex(lat + dLat, grid.cell);

    for (qint64 ix = ix0; ix <= ix1; ++ix) {
        for (qint64 iy = iy0; iy <= iy1; ++iy) {
            const auto cell = grid.cells.constFind(cellKey(ix, iy));
            if (cell == grid.cells.constEnd())
                continue;
            for (quint32 ordinal : *cell) {
                const SegmentRef &seg = grid.segments.at(ordinal);
                if (seg.wayId == excludeWay)
                    continue;
                // 包围盒粗筛：绝大多数候选线段在这一步就被排除，不必做投影运算
                if (lon < std::min(seg.a->lon, seg.b->lon) - dLon
                    || lon > std::max(seg.a->lon, seg.b->lon) + dLon
                    || lat < std::min(seg.a->lat, seg.b->lat) - dLat
                    || lat > std::max(seg.a->lat, seg.b->lat) + dLat)
                    continue;
                const Projection p = projectOnSegment(lon, lat, seg.a->lon, seg.a->lat,
                                                      seg.b->lon, seg.b->lat);
                if (p.distance2 > radius2)
                    continue;
                if (best.found && p.distance2 >= best.distance2)
                    continue;
                best.found = true;
                best.distance2 = p.distance2;
                best.wayId = seg.wayId;
                best.index = seg.index;
                best.projection = p;
                if (squaredMeters(p.lon, p.lat, seg.a->lon, seg.a->lat) <= vertexJoin2)
                    best.vertexId = seg.a->id;
                else if (squaredMeters(p.lon, p.lat, seg.b->lon, seg.b->lat) <= vertexJoin2)
                    best.vertexId = seg.b->id;
                else
                    best.vertexId = 0;
            }
        }
    }
    return best;
}

// 一次插入计划：把 nodeId 搬到投影点，并插进 wayId 的 index 号线段中间
struct InsertPlan {
    qint64 wayId = 0;    // 被插入的目标路径
    int index = 0;
    double t = 0.0;
    qint64 nodeId = 0;   // 被吸附的悬挂端点（它将被搬到投影点）
    qint64 ownerWayId = 0; // 端点所属路径：多个吸附点重合时改点要改这条路径
    double lon = 0.0;
    double lat = 0.0;
};

// 一次并点计划：悬挂路径 wayId 的端点 from 改指既有节点 to
struct JoinPlan {
    qint64 wayId = 0;
    qint64 from = 0;
    qint64 to = 0;
};

// 两个悬挂端点被吸到同一处时只保留一个插入点：各插各的会在投影点旁边凭空造出
// 一对间距不足重复阈值的节点，复检立刻又把它们报到「重复节点」里——清洗自己
// 制造问题是最难向用户解释的那类缺陷。第二个端点改为并到第一个端点上（改指
// 同一个节点 id），几何上等价，拓扑上还多了一个连接
void foldCoincidentInserts(QVector<InsertPlan> &inserts, QVector<JoinPlan> &joins,
                           double toleranceMeters)
{
    if (inserts.size() < 2 || toleranceMeters <= 0.0)
        return;

    const double cell = std::max(toleranceMeters / kMetersPerDegreeLat, 1e-9);
    const double tolerance2 = toleranceMeters * toleranceMeters;
    QHash<quint64, QVector<int>> buckets; // 已保留的插入点所在格 → kept 下标
    buckets.reserve(inserts.size());
    QVector<InsertPlan> kept;
    kept.reserve(inserts.size());

    for (const InsertPlan &plan : std::as_const(inserts)) {
        const qint64 ix = cellIndex(plan.lon, cell);
        const qint64 iy = cellIndex(plan.lat, cell);
        int hit = -1;
        for (qint64 dx = -1; dx <= 1 && hit < 0; ++dx) {
            for (qint64 dy = -1; dy <= 1 && hit < 0; ++dy) {
                const auto bucket = buckets.constFind(cellKey(ix + dx, iy + dy));
                if (bucket == buckets.constEnd())
                    continue;
                for (int index : *bucket) {
                    const InsertPlan &other = kept.at(index);
                    if (squaredMeters(plan.lon, plan.lat, other.lon, other.lat) <= tolerance2) {
                        hit = index;
                        break;
                    }
                }
            }
        }
        if (hit >= 0) {
            joins.append({ plan.ownerWayId, plan.nodeId, kept.at(hit).nodeId });
            continue;
        }
        buckets[cellKey(ix, iy)].append(kept.size());
        kept.append(plan);
    }

    inserts = std::move(kept);
}

// 落地阶段：按路径一次性重建引用表。同一路径上的多个插入点先按「线段下标升序、
// 同线段内按参数 t 升序」排好，遍历原始引用表时依次插入，因此不会互相错位
void applyInserts(OsmData &data, const QVector<InsertPlan> &plans, QSet<qint64> &touched)
{
    QHash<qint64, QVector<InsertPlan>> byWay;
    byWay.reserve(plans.size());
    for (const InsertPlan &plan : plans)
        byWay[plan.wayId].append(plan);

    for (auto it = byWay.begin(); it != byWay.end(); ++it) {
        auto wayIt = data.ways.find(it.key());
        if (wayIt == data.ways.end())
            continue;
        QVector<InsertPlan> &list = it.value();
        std::sort(list.begin(), list.end(), [](const InsertPlan &a, const InsertPlan &b) {
            if (a.index != b.index)
                return a.index < b.index;
            return a.t < b.t;
        });

        // 被吸附的端点搬到投影点上：两条路径共用一个节点，几何才是连续的
        for (const InsertPlan &plan : std::as_const(list)) {
            auto node = data.nodes.find(plan.nodeId);
            if (node != data.nodes.end()) {
                node->lon = plan.lon;
                node->lat = plan.lat;
            }
        }

        const QVector<qint64> original = wayIt->nodeIds;
        QVector<qint64> rebuilt;
        rebuilt.reserve(original.size() + list.size());
        int next = 0;
        for (int i = 0; i < original.size(); ++i) {
            rebuilt.append(original.at(i));
            if (i + 1 >= original.size())
                continue;
            while (next < list.size() && list.at(next).index < i)
                ++next; // 下标越界的计划（理论上不会出现）直接跳过
            while (next < list.size() && list.at(next).index == i)
                rebuilt.append(list.at(next++).nodeId);
        }
        wayIt->nodeIds = std::move(rebuilt);
        touched.insert(it.key());
    }
}

// 并点落地：把悬挂路径的端点引用换成既有节点。端点度数为 1 意味着它只出现在
// 这一条路径里，但这里仍然整体替换——少一次假设，少一类「只有一个端点是它」
// 的病态数据带来的漏改
void applyJoins(OsmData &data, const QVector<JoinPlan> &plans, QSet<qint64> &touched)
{
    for (const JoinPlan &plan : plans) {
        auto wayIt = data.ways.find(plan.wayId);
        if (wayIt == data.ways.end())
            continue;
        bool changed = false;
        for (qint64 &id : wayIt->nodeIds) {
            if (id == plan.from) {
                id = plan.to;
                changed = true;
            }
        }
        if (changed)
            touched.insert(plan.wayId);
    }
}

// 删除退化路径，并把它们从关系成员里摘掉。关系里留着一个已经不存在的 way
// 引用，导出后就是一条指向空几何的成员，比丢成员更难排查
void dropWays(OsmData &data, const QSet<qint64> &victims, CleanReport &report)
{
    if (victims.isEmpty())
        return;
    for (qint64 id : victims)
        data.ways.remove(id);
    for (auto it = data.relations.begin(); it != data.relations.end(); ++it) {
        QVector<RelationMember> members;
        members.reserve(it->members.size());
        for (const RelationMember &member : std::as_const(it->members)) {
            if (member.type == RelationMember::Type::Way && victims.contains(member.ref))
                continue;
            members.append(member);
        }
        it->members = std::move(members);
    }
    report.removedWays += victims.size();
}

// 合并重复节点：组内最小 id 为代表，其余节点的标签按键补齐到代表上
// （代表已有的键优先——它是检查口径里「保留下来」的那一个，语义上更可靠），
// 再把路径与关系的节点引用统一改指代表，最后删掉多余节点
void mergeDuplicates(OsmData &data, const QVector<qa::TopologyIssue> &groups, CleanReport &report,
                     QSet<qint64> &touched, std::atomic_bool *cancel)
{
    QHash<qint64, qint64> replacement; // 被合并节点 → 代表节点
    replacement.reserve(groups.size() * 2);

    for (const qa::TopologyIssue &issue : groups) {
        if (cancel && cancel->load(std::memory_order_relaxed))
            return;

        QVector<qint64> members;
        members.reserve(issue.relatedIds.size() + 1);
        // 逐个确认节点还在：报告可能来自上一次清洗之前的数据，或者同一组在
        // 上一轮里已经被合并过。不能直接拿 issue.id 当代表——operator[] 会给
        // 一个不存在的键插入默认节点，凭空造出一个 id 为 0 的要素
        const auto collect = [&data, &members](qint64 id) {
            if (data.nodes.contains(id) && !members.contains(id))
                members.append(id);
        };
        collect(issue.id);
        for (qint64 id : issue.relatedIds)
            collect(id);
        if (members.size() < 2)
            continue;

        // 代表元取组内最小 id，与检查报告的分组口径一致
        std::sort(members.begin(), members.end());
        const qint64 representative = members.first();
        QVector<Tag> &repTags = data.nodes[representative].tags;
        for (int i = 1; i < members.size(); ++i) {
            const qint64 member = members.at(i);
            const auto nodeIt = data.nodes.constFind(member);
            if (nodeIt == data.nodes.constEnd())
                continue;
            for (const Tag &tag : nodeIt->tags) {
                bool exists = false;
                for (const Tag &own : std::as_const(repTags)) {
                    if (own.key == tag.key) {
                        exists = true;
                        break;
                    }
                }
                if (!exists)
                    repTags.append(tag);
            }
            replacement.insert(member, representative);
        }
        ++report.mergedDuplicateGroups;
        report.mergedDuplicateNodes += members.size() - 1;
    }

    if (replacement.isEmpty())
        return;

    // 「节点 → 所在路径」的反向索引只登记重复组涉及的节点：全部节点都登记的话
    // 省下来的只是路径的一次全表扫描，代价却是几千万条哈希项的内存
    for (auto it = data.ways.constBegin(); it != data.ways.constEnd(); ++it) {
        if (cancel && cancel->load(std::memory_order_relaxed))
            return;
        for (qint64 id : it.value().nodeIds) {
            if (replacement.contains(id)) {
                touched.insert(it.key());
                break;
            }
        }
    }

    // 关系里的节点成员同样要改指代表：不改的话关系会引用一个已被删除的节点，
    // 而孤立节点判定把「被关系引用的节点」视为有效，这条引用本身也会悬空
    for (auto it = data.relations.begin(); it != data.relations.end(); ++it) {
        for (RelationMember &member : it->members) {
            if (member.type != RelationMember::Type::Node)
                continue;
            const auto found = replacement.constFind(member.ref);
            if (found != replacement.constEnd())
                member.ref = *found;
        }
    }

    // 被合并节点在路径里的引用改指代表。只处理上一步登记过的路径：这一份
    // 反向索引就是「哪些路径用了重复节点」的答案，不必再扫一遍全表
    for (qint64 wayId : std::as_const(touched)) {
        auto wayIt = data.ways.find(wayId);
        if (wayIt == data.ways.end())
            continue;
        for (qint64 &id : wayIt->nodeIds) {
            const auto found = replacement.constFind(id);
            if (found != replacement.constEnd())
                id = *found;
        }
    }

    for (auto it = replacement.constBegin(); it != replacement.constEnd(); ++it)
        data.nodes.remove(it.key());
}

// 清扫孤立节点：无标签 + 不被任何路径引用 + 不被任何关系引用。
// 为什么在最后统一扫而不是只用检查报告里的清单：合并与吸附都可能让一个没有
// 标签的节点失去最后一个引用（例如端点被并到既有节点上），这些「新产生」的
// 孤立节点不会出现在清洗前的报告里，只在最后扫一遍才不会漏
void removeIsolatedNodes(OsmData &data, CleanReport &report, Progress &progress,
                         std::atomic_bool *cancel)
{
    QVector<qint64> references;
    for (auto it = data.ways.constBegin(); it != data.ways.constEnd(); ++it) {
        const Way &way = it.value();
        for (qint64 id : way.nodeIds)
            references.append(id);
    }
    std::sort(references.begin(), references.end());
    progress.set(0.90);

    QSet<qint64> relationNodeRefs;
    if (!data.relations.isEmpty()) {
        for (auto it = data.relations.constBegin(); it != data.relations.constEnd(); ++it) {
            for (const RelationMember &member : it.value().members) {
                if (member.type == RelationMember::Type::Node)
                    relationNodeRefs.insert(member.ref);
            }
        }
    }

    QVector<qint64> victims;
    for (auto it = data.nodes.constBegin(); it != data.nodes.constEnd(); ++it) {
        if (cancel && cancel->load(std::memory_order_relaxed))
            return;
        const Node &node = it.value();
        if (!node.tags.isEmpty())
            continue; // 带标签的游离节点是合法 POI
        if (isReferenced(references, node.id) || relationNodeRefs.contains(node.id))
            continue;
        victims.append(node.id);
    }
    for (qint64 id : std::as_const(victims))
        data.nodes.remove(id);
    report.removedIsolatedNodes += victims.size();
    progress.set(0.97);
}

// 删除节点与改点之后，文件范围与节点极值都失效了，按现存节点重算一遍。
// 与 app::applyEdit 的做法一致：源文件声明的 bounds 描述的是「原始覆盖面」，
// 清洗后不再是几何约束，留着会让画布在一个已经没有要素的区域里缩放
void recomputeExtent(OsmData &data)
{
    data.bounds = {};
    data.nodeExtent = {};
    for (auto it = data.nodes.constBegin(); it != data.nodes.constEnd(); ++it) {
        const Node &node = it.value();
        auto &b = data.nodeExtent;
        if (!b.valid) {
            b = { true, node.lat, node.lon, node.lat, node.lon };
        } else {
            b.minLon = std::min(b.minLon, node.lon);
            b.maxLon = std::max(b.maxLon, node.lon);
            b.minLat = std::min(b.minLat, node.lat);
            b.maxLat = std::max(b.maxLat, node.lat);
        }
    }
    data.bounds = data.nodeExtent;
}

} // namespace

CleanResult cleanTopology(const OsmData &source, const qa::TopologyReport &issues,
                          const CleanOptions &options, std::function<void(double)> progress,
                          std::atomic_bool *cancel)
{
    CleanResult result;
    CleanReport &report = result.report;
    QElapsedTimer timer;
    timer.start();

    const auto cancelled = [cancel] {
        return cancel && cancel->load(std::memory_order_relaxed);
    };

    // 汇总模式的数据没有要素可改，必须显式拒绝：静默返回「零修复」比报错更危险
    if (source.summaryOnly) {
        report.error = QStringLiteral("数据处于汇总模式，不含完整要素，无法执行清洗");
        report.elapsedMs = timer.elapsed();
        return result;
    }
    // 报告本身失败（检查被取消、数据不完整）时没有可信的问题清单，不能盲改
    if (!issues.ok()) {
        report.error = issues.error;
        report.elapsedMs = timer.elapsed();
        return result;
    }
    if (cancelled()) {
        report.error = QStringLiteral("清洗已取消");
        report.elapsedMs = timer.elapsed();
        return result;
    }

    report.truncated = issues.truncated;
    Progress tick(progress);

    // 全程只改这份私有副本：任何一步失败或取消，调用方手里的数据都保持原样
    auto data = std::make_shared<OsmData>(source);
    tick.set(0.05);

    QSet<qint64> touchedWays;

    // ------------------------------------------------------------------------
    // 阶段 1（0.05 → 0.35）：合并重复节点
    // ------------------------------------------------------------------------
    if (options.mergeDuplicates && !issues.duplicates.isEmpty()) {
        mergeDuplicates(*data, issues.duplicates, report, touchedWays, cancel);
        if (cancelled()) {
            report.error = QStringLiteral("清洗已取消");
            report.elapsedMs = timer.elapsed();
            return result;
        }
    }
    tick.set(0.35);

    // ------------------------------------------------------------------------
    // 阶段 2（0.35 → 0.80）：悬挂端点吸附
    // ------------------------------------------------------------------------
    if (options.snapDangling && !issues.dangling.isEmpty()) {
        // 引用次数表：合并之后重新算，端点是否仍「只被自己引用」以这份为准
        QVector<qint64> references;
        for (auto it = data->ways.constBegin(); it != data->ways.constEnd(); ++it) {
            const Way &way = it.value();
            references.append(way.nodeIds);
        }
        std::sort(references.begin(), references.end());
        tick.set(0.40);

        SegmentGrid grid;
        buildSegmentGrid(*data, options.snapToleranceMeters, grid, cancel, tick);
        if (cancelled()) {
            report.error = QStringLiteral("清洗已取消");
            report.elapsedMs = timer.elapsed();
            return result;
        }

        QVector<InsertPlan> inserts;
        QVector<JoinPlan> joins;
        int counter = 0;
        const int total = issues.dangling.size();
        for (const qa::TopologyIssue &issue : issues.dangling) {
            if (cancelled()) {
                report.error = QStringLiteral("清洗已取消");
                report.elapsedMs = timer.elapsed();
                return result;
            }
            if ((++counter % 256) == 0)
                tick.set(0.55 + 0.25 * double(counter) / std::max(1, total));

            const auto wayIt = data->ways.constFind(issue.id);
            if (wayIt == data->ways.constEnd()) {
                report.skippedStale += issue.relatedIds.size();
                continue; // 路径在合并阶段已被删除（退化）
            }
            // 只给道路做吸附：把河流、围栏、建筑轮廓的端点和道路接起来是凭空造拓扑
            if (!hasTag(*wayIt, QLatin1String("highway"))) {
                ++report.skippedNonRoad;
                continue;
            }
            // 桥梁 / 隧道 / 分层道路的端点是「本来就该断开」的，一律不动
            if (isStacked(*wayIt)) {
                ++report.skippedStructured;
                continue;
            }
            if (!issue.confirmed && !options.snapUnconfirmed) {
                ++report.skippedUnconfirmed; // 合法尽头路：报出来是为了可查，不是错误
                continue;
            }

            for (qint64 endpointId : issue.relatedIds) {
                if (referenceCount(references, endpointId) != 1) {
                    ++report.skippedStale; // 已被别的改动接上，或本来就不是悬挂端点
                    continue;
                }
                const auto nodeIt = data->nodes.constFind(endpointId);
                if (nodeIt == data->nodes.constEnd()) {
                    ++report.skippedStale;
                    continue;
                }
                const Node node = *nodeIt;
                const Nearest best = findNearest(grid, node.lon, node.lat, issue.id,
                                                 options.snapToleranceMeters,
                                                 options.joinVertexMeters);
                if (!best.found) {
                    ++report.unresolvedEndpoints;
                    continue;
                }
                if (best.vertexId != 0) {
                    joins.append({ issue.id, endpointId, best.vertexId });
                    ++report.joinedToExistingNodes;
                } else {
                    inserts.append({ best.wayId, best.index, best.projection.t, endpointId,
                                     issue.id, best.projection.lon, best.projection.lat });
                }
                ++report.snappedEndpoints;
            }
        }

        // 线段索引是整份实现里最占内存的结构（省级数据下几千万条），
        // 查询结束后立刻释放，避免与后面的孤立节点扫描峰值叠加
        grid.clear();

        // 落到同一处的多个吸附点先合并成一个节点，否则吸附本身就会产出新的
        // 重复节点组（实测省级数据下约百分之九的插入点会撞在一起）
        foldCoincidentInserts(inserts, joins, std::max(options.joinVertexMeters,
                                                       kMinVertexJoinMeters));

        // 先插入（计划里的下标是按查询时的引用表算的），再并点（只按 id 替换，
        // 与下标无关）；两个顺序颠倒会让插入位置错位
        applyInserts(*data, inserts, touchedWays);
        applyJoins(*data, joins, touchedWays);
        tick.set(0.90);
    }

    // ------------------------------------------------------------------------
    // 阶段 3（0.90 → 0.97）：整理路径引用表，删除退化路径
    // ------------------------------------------------------------------------
    if (!touchedWays.isEmpty()) {
        QSet<qint64> victims;
        for (qint64 id : std::as_const(touchedWays)) {
            auto it = data->ways.find(id);
            if (it == data->ways.end())
                continue;
            // 无论是否删除，先把相邻重复引用折叠掉：并点时 [A, B] 变成 [A, A]
            // 就是这里收拾的
            if (!normalizeNodeIds(*it))
                victims.insert(id);
        }
        if (options.dropDegenerateWays)
            dropWays(*data, victims, report);
    }
    report.touchedWays = touchedWays.size();

    // ------------------------------------------------------------------------
    // 阶段 4（0.97 → 1.0）：清扫孤立节点并重算范围
    // ------------------------------------------------------------------------
    if (options.removeIsolated) {
        removeIsolatedNodes(*data, report, tick, cancel);
        if (cancelled()) {
            report.error = QStringLiteral("清洗已取消");
            report.elapsedMs = timer.elapsed();
            return result;
        }
    }
    recomputeExtent(*data);
    tick.set(1.0);

    result.data = std::move(data);
    report.elapsedMs = timer.elapsed();
    return result;
}

} // namespace cleaner
} // namespace osm
