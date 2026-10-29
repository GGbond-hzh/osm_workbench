// ============================================================================
// tst_cleaner.cpp —— 拓扑自动清洗单元测试（Qt Test）
// 所属：tests（经 ctest 运行，链接 osm_core）
//
// 作用：覆盖三类修复的正面行为与「有意不改」的边界：孤立节点只删无标签无引用
//       的那些；重复节点合并后路径与关系的引用都改指代表、标签按补齐而不覆盖；
//       确认断链的端点被搬到最近线段的投影点并插入目标路径；合法尽头路、非道路
//       路径、立交端点保持原样；合并造成的退化路径连同关系成员一起删除；
//       汇总数据与失败报告被拒绝；取消时不返回任何数据。
// 思路：不依赖文件 IO，直接构造 OsmData 夹具（照 tst_topology 的做法）。坐标以
//       湖北一带为原点，偏移量都写成「多少米」，断言里的距离关系一眼可读。
//       每条用例在清洗后都再跑一次 checkTopology 作为「闭环验收」——只看修复
//       计数是自说自话，只有复检结果才证明数据真的变干净了。
// 调用：由 tests/CMakeLists.txt 注册为 ctest 用例。
// ============================================================================

#include "algo/cleaner/topologyclean.h"
#include "algo/qa/topologycheck.h"
#include "data/osm/element.h"
#include "data/osm/osmdata.h"

#include <QtTest>

#include <atomic>
#include <cmath>

namespace {

constexpr double kPi = 3.14159265358979323846;
// 夹具原点，取湖北一带的经纬度
constexpr double kBaseLon = 114.3000000;
constexpr double kBaseLat = 30.5000000;

double metersToLat(double meters)
{
    return meters / 111320.0;
}

double metersToLon(double meters)
{
    return meters / (111320.0 * std::cos(kBaseLat * kPi / 180.0));
}

osm::Tag tag(const QString &key, const QString &value)
{
    return { key, value };
}

osm::Node makeNode(qint64 id, double lon, double lat, const QVector<osm::Tag> &tags = {})
{
    osm::Node node;
    node.id = id;
    node.lon = lon;
    node.lat = lat;
    node.tags = tags;
    return node;
}

osm::Way makeWay(qint64 id, const QVector<qint64> &nodeIds,
                 const QVector<osm::Tag> &tags = {})
{
    osm::Way way;
    way.id = id;
    way.nodeIds = nodeIds;
    way.tags = tags;
    return way;
}

osm::Way road(qint64 id, const QVector<qint64> &nodeIds)
{
    return makeWay(id, nodeIds, { tag(QStringLiteral("highway"), QStringLiteral("residential")) });
}

// 只跑指定的一项检查，避免其余检查项的问题混进断言
osm::qa::TopologyOptions only(osm::qa::IssueType type)
{
    osm::qa::TopologyOptions options;
    options.dangling = (type == osm::qa::IssueType::DanglingEdge);
    options.isolated = (type == osm::qa::IssueType::IsolatedNode);
    options.duplicate = (type == osm::qa::IssueType::DuplicateNode);
    return options;
}

// 一条南北向道路 10（节点 1-2-3），北端节点 3 停在闭合环路 20 的北边线段下方
// 5 m 处：检查会把它判为「确认断链」，清洗应当把节点 3 接到环路上
osm::OsmData roadEndingUnderRing(bool bridgeRing)
{
    osm::OsmData data;
    data.nodes.insert(1, makeNode(1, kBaseLon, kBaseLat));
    data.nodes.insert(2, makeNode(2, kBaseLon, kBaseLat + metersToLat(20)));
    data.nodes.insert(3, makeNode(3, kBaseLon, kBaseLat + metersToLat(40)));
    data.nodes.insert(6, makeNode(6, kBaseLon - metersToLon(10), kBaseLat + metersToLat(45)));
    data.nodes.insert(7, makeNode(7, kBaseLon + metersToLon(10), kBaseLat + metersToLat(45)));
    data.nodes.insert(8, makeNode(8, kBaseLon + metersToLon(10), kBaseLat + metersToLat(35)));
    data.nodes.insert(9, makeNode(9, kBaseLon - metersToLon(10), kBaseLat + metersToLat(35)));

    QVector<osm::Tag> ringTags{ tag(QStringLiteral("highway"), QStringLiteral("residential")) };
    if (bridgeRing)
        ringTags.append(tag(QStringLiteral("bridge"), QStringLiteral("yes")));
    data.ways.insert(10, road(10, { 1, 2, 3 }));
    data.ways.insert(20, makeWay(20, { 6, 7, 8, 9, 6 }, ringTags));
    return data;
}

} // namespace

class TstCleaner : public QObject
{
    Q_OBJECT
private slots:
    void removesOnlyRealIsolatedNodes();
    void mergesDuplicateNodesAndRewiresReferences();
    void mergesTagsWithoutOverwritingRepresentative();
    void snapsConfirmedDanglingEndpoint();
    void snappingBesideVertexDoesNotCreateDuplicate();
    void snappingTwoEndpointsToOneSpotSharesNode();
    void leavesLegalDeadEndAlone();
    void skipsNonRoadWays();
    void skipsStackedTargets();
    void skipsDanglingWayOnBridge();
    void dropsWayMadeDegenerateByMerge();
    void foldsConsecutiveDuplicateReferences();
    void rejectsSummaryOnlyData();
    void rejectsFailedReport();
    void cancelReturnsNoData();
    void propagatesTruncatedFlag();
    void sourceIsNeverModified();
};

// 孤立节点只删「无标签 + 无路径引用 + 无关系引用」的那一类
void TstCleaner::removesOnlyRealIsolatedNodes()
{
    osm::OsmData data;
    // 带标签的游离 POI —— 保留
    data.nodes.insert(1, makeNode(1, kBaseLon, kBaseLat,
                                  { tag(QStringLiteral("amenity"), QStringLiteral("bench")) }));
    // 被路径引用 —— 保留
    data.nodes.insert(2, makeNode(2, kBaseLon, kBaseLat + metersToLat(10)));
    data.nodes.insert(3, makeNode(3, kBaseLon, kBaseLat + metersToLat(20)));
    // 无标签、无引用 —— 删
    data.nodes.insert(4, makeNode(4, kBaseLon, kBaseLat + metersToLat(30)));
    data.nodes.insert(5, makeNode(5, kBaseLon, kBaseLat + metersToLat(40)));
    // 无标签、不被路径引用，但被关系引用 —— 保留（与检查口径一致）
    data.nodes.insert(6, makeNode(6, kBaseLon, kBaseLat + metersToLat(50)));

    data.ways.insert(10, road(10, { 2, 3 }));
    osm::Relation relation;
    relation.id = 900;
    relation.members = { { osm::RelationMember::Type::Node, 6, QStringLiteral("admin_centre") } };
    data.relations.insert(900, relation);

    const auto issues = osm::qa::checkTopology(data);

    osm::cleaner::CleanOptions options;
    options.mergeDuplicates = false;
    options.snapDangling = false;
    const auto cleaned = osm::cleaner::cleanTopology(data, issues, options);

    QVERIFY2(cleaned.report.ok(), qPrintable(cleaned.report.error));
    QVERIFY(cleaned.data);
    QCOMPARE(cleaned.report.removedIsolatedNodes, qint64(2));
    QVERIFY(!cleaned.data->nodes.contains(4));
    QVERIFY(!cleaned.data->nodes.contains(5));
    QVERIFY(cleaned.data->nodes.contains(1));
    QVERIFY(cleaned.data->nodes.contains(6));

    // 闭环验收：复检不应再报孤立节点
    const auto after = osm::qa::checkTopology(*cleaned.data);
    QCOMPARE(after.isolatedCount, qint64(0));
}

// 重复节点合并：保留最小 id，路径引用改指代表，其余节点被删除
void TstCleaner::mergesDuplicateNodesAndRewiresReferences()
{
    osm::OsmData data;
    data.nodes.insert(1, makeNode(1, kBaseLon, kBaseLat));
    data.nodes.insert(2, makeNode(2, kBaseLon, kBaseLat)); // 与 1 完全重合
    data.nodes.insert(3, makeNode(3, kBaseLon, kBaseLat + metersToLat(20)));
    data.ways.insert(10, road(10, { 1, 3 }));
    data.ways.insert(20, road(20, { 2, 3 }));

    const auto issues = osm::qa::checkTopology(data);
    QCOMPARE(issues.duplicateGroupCount, qint64(1));

    osm::cleaner::CleanOptions options;
    options.snapDangling = false;
    const auto cleaned = osm::cleaner::cleanTopology(data, issues, options);

    QVERIFY2(cleaned.report.ok(), qPrintable(cleaned.report.error));
    QCOMPARE(cleaned.report.mergedDuplicateGroups, qint64(1));
    QCOMPARE(cleaned.report.mergedDuplicateNodes, qint64(1));
    QVERIFY(cleaned.data->nodes.contains(1));
    QVERIFY(!cleaned.data->nodes.contains(2));
    // 路径 20 原来引用节点 2，必须改指代表节点 1，否则它指向一个不存在的节点
    QCOMPARE(cleaned.data->ways.value(20).nodeIds, (QVector<qint64>{ 1, 3 }));

    const auto after = osm::qa::checkTopology(*cleaned.data);
    QCOMPARE(after.duplicateGroupCount, qint64(0));
}

// 标签合并是「按键补齐」而不是「整份覆盖」：代表已有的值不能被成员的覆盖掉
void TstCleaner::mergesTagsWithoutOverwritingRepresentative()
{
    osm::OsmData data;
    data.nodes.insert(1, makeNode(1, kBaseLon, kBaseLat,
                                  { tag(QStringLiteral("amenity"), QStringLiteral("drinking_water")),
                                    tag(QStringLiteral("name"), QStringLiteral("饮水点")) }));
    data.nodes.insert(2, makeNode(2, kBaseLon, kBaseLat,
                                  { tag(QStringLiteral("amenity"), QStringLiteral("fountain")),
                                    tag(QStringLiteral("operator"), QStringLiteral("市政")) }));
    // 用一条路径引用两者，避免它们同时被算作孤立节点而干扰断言
    data.nodes.insert(3, makeNode(3, kBaseLon + metersToLon(30), kBaseLat));
    data.ways.insert(10, road(10, { 1, 3 }));
    data.ways.insert(20, road(20, { 2, 3 }));

    const auto issues = osm::qa::checkTopology(data);

    osm::cleaner::CleanOptions options;
    options.snapDangling = false;
    const auto cleaned = osm::cleaner::cleanTopology(data, issues, options);
    QVERIFY2(cleaned.report.ok(), qPrintable(cleaned.report.error));

    const osm::Node &node = cleaned.data->nodes.value(1);
    QCOMPARE(node.tags.size(), 3);
    QCOMPARE(node.tags.at(0).value, QStringLiteral("drinking_water")); // 代表原有的值不动
    QCOMPARE(node.tags.at(1).value, QStringLiteral("饮水点"));
    QCOMPARE(node.tags.at(2).key, QStringLiteral("operator")); // 成员独有的键补进来
}

// 确认断链：端点搬到最近线段的投影点，并插入目标路径，两条路真正共用该节点
void TstCleaner::snapsConfirmedDanglingEndpoint()
{
    osm::OsmData data = roadEndingUnderRing(false);

    const auto issues = osm::qa::checkTopology(data);
    QCOMPARE(issues.danglingCount, qint64(1));
    QVERIFY(issues.dangling.first().confirmed);

    const auto cleaned = osm::cleaner::cleanTopology(data, issues);
    QVERIFY2(cleaned.report.ok(), qPrintable(cleaned.report.error));
    QCOMPARE(cleaned.report.snappedEndpoints, qint64(1));
    QCOMPARE(cleaned.report.joinedToExistingNodes, qint64(0)); // 落在中间，走插点逻辑
    QCOMPARE(cleaned.report.removedWays, qint64(0));

    // 节点 3 被搬到了环路北边线段（纬度 +45 m）上
    const osm::Node &end = cleaned.data->nodes.value(3);
    QVERIFY(std::abs(end.lat - (kBaseLat + metersToLat(45))) < 1e-9);
    // 环路从 5 个引用变成 6 个：节点 3 插在 6 与 7 之间
    const QVector<qint64> ring = cleaned.data->ways.value(20).nodeIds;
    QCOMPARE(ring.size(), 6);
    QCOMPARE(ring.at(1), qint64(3));
    QCOMPARE(ring.at(0), qint64(6));
    QCOMPARE(ring.at(2), qint64(7));

    // 闭环验收：接上之后不应再有确认断链（另一头 1 号端点仍在开阔地，
    // 属于待确认的合法尽头路，按策略保留）
    const auto after = osm::qa::checkTopology(*cleaned.data);
    QCOMPARE(after.danglingConfirmedCount, qint64(0));
    QCOMPARE(after.danglingCount, qint64(1));
}

// 投影点落在既有顶点旁 0.22 m（不足重复阈值 0.5 m，但远大于「几乎重合」）时，
// 必须共用那个顶点而不是插新点：插进去就等于清洗自己造了一对重复节点
void TstCleaner::snappingBesideVertexDoesNotCreateDuplicate()
{
    osm::OsmData data;
    // 东西向道路 20：西侧拖出 100 m、东侧拖出 150 m，让它自己的两个端点离
    // 待吸附的道路足够远（否则它们也会被判定为「确认断链」）
    data.nodes.insert(5, makeNode(5, kBaseLon - metersToLon(100), kBaseLat));
    data.nodes.insert(6, makeNode(6, kBaseLon, kBaseLat)); // 投影点旁边的那个顶点
    data.nodes.insert(7, makeNode(7, kBaseLon + metersToLon(50), kBaseLat));
    data.nodes.insert(8, makeNode(8, kBaseLon + metersToLon(150), kBaseLat));
    data.ways.insert(20, road(20, { 5, 6, 7, 8 }));

    // 南北向道路 10：南端节点 3 停在道路 20 北侧 0.5 m、顶点 6 东侧 0.3 m 处。
    // 它与节点 6 相距 0.58 m，清洗前不算重复；投影点却只离顶点 0.3 m
    data.nodes.insert(2, makeNode(2, kBaseLon + metersToLon(0.3), kBaseLat + metersToLat(40)));
    data.nodes.insert(3, makeNode(3, kBaseLon + metersToLon(0.3),
                                  kBaseLat + metersToLat(0.5)));
    data.ways.insert(10, road(10, { 2, 3 }));

    const auto issues = osm::qa::checkTopology(data);
    // 道路 10 一条 + 道路 20 一条（报告按「边」计，一条路的两个悬挂端点算一条）
    QCOMPARE(issues.danglingCount, qint64(2));
    QCOMPARE(issues.duplicateGroupCount, qint64(0)); // 清洗前本来没有重复节点

    const auto cleaned = osm::cleaner::cleanTopology(data, issues);
    QVERIFY2(cleaned.report.ok(), qPrintable(cleaned.report.error));
    QCOMPARE(cleaned.report.snappedEndpoints, qint64(1));
    QCOMPARE(cleaned.report.joinedToExistingNodes, qint64(1)); // 并到顶点 6，不插点
    QCOMPARE(cleaned.report.skippedUnconfirmed, qint64(1));    // 道路 20 那条边
    QCOMPARE(cleaned.report.unresolvedEndpoints, qint64(1));   // 节点 2 周边没有道路
    // 节点 3 失去最后一个引用后被当作孤立节点清掉，路径 10 直接以 6 收尾
    QVERIFY(!cleaned.data->nodes.contains(3));
    QCOMPARE(cleaned.data->ways.value(10).nodeIds, (QVector<qint64>{ 2, 6 }));
    QCOMPARE(cleaned.data->ways.value(20).nodeIds.size(), 4); // 道路 20 没被插点

    // 闭环验收：吸附不能留下任何重复节点组
    const auto after = osm::qa::checkTopology(*cleaned.data);
    QCOMPARE(after.duplicateGroupCount, qint64(0));
    QCOMPARE(after.danglingConfirmedCount, qint64(0));
}

// 两条路的悬挂端点吸到同一个投影点时，只插一个节点、另一条路并到它上面：
// 各插各的会得到一对间距为零的重复节点
void TstCleaner::snappingTwoEndpointsToOneSpotSharesNode()
{
    osm::OsmData data;
    data.nodes.insert(6, makeNode(6, kBaseLon, kBaseLat));
    data.nodes.insert(7, makeNode(7, kBaseLon + metersToLon(50), kBaseLat));
    data.ways.insert(20, road(20, { 6, 7 }));

    // 两条道路都竖直停在经度 20 m 处：一条从北侧 3 m 往北，一条从南侧 3 m 往南，
    // 投影到道路 20 上就是同一个点
    data.nodes.insert(2, makeNode(2, kBaseLon + metersToLon(20), kBaseLat + metersToLat(40)));
    data.nodes.insert(3, makeNode(3, kBaseLon + metersToLon(20), kBaseLat + metersToLat(3)));
    data.ways.insert(10, road(10, { 2, 3 }));
    data.nodes.insert(4, makeNode(4, kBaseLon + metersToLon(20), kBaseLat - metersToLat(40)));
    data.nodes.insert(5, makeNode(5, kBaseLon + metersToLon(20), kBaseLat - metersToLat(3)));
    data.ways.insert(11, road(11, { 4, 5 }));

    const auto issues = osm::qa::checkTopology(data);
    QCOMPARE(issues.duplicateGroupCount, qint64(0)); // 3 与 5 相距 6 m，本来不算重复

    const auto cleaned = osm::cleaner::cleanTopology(data, issues);
    QVERIFY2(cleaned.report.ok(), qPrintable(cleaned.report.error));
    QCOMPARE(cleaned.report.snappedEndpoints, qint64(2));

    // 两条路最后一个节点是同一个 id：只插了一个节点，另一条并了过来
    const QVector<qint64> a = cleaned.data->ways.value(10).nodeIds;
    const QVector<qint64> b = cleaned.data->ways.value(11).nodeIds;
    QCOMPARE(a.size(), 2);
    QCOMPARE(b.size(), 2);
    QCOMPARE(a.last(), b.last());
    // 道路 20 只多了一个节点（不是两个重合节点）
    QCOMPARE(cleaned.data->ways.value(20).nodeIds.size(), 3);

    const auto after = osm::qa::checkTopology(*cleaned.data);
    QCOMPARE(after.duplicateGroupCount, qint64(0));
    QCOMPARE(after.danglingConfirmedCount, qint64(0));
}

// 合法尽头路：周边没有别的道路，按策略不动，只在报告里计数
void TstCleaner::leavesLegalDeadEndAlone()
{
    osm::OsmData data;
    data.nodes.insert(1, makeNode(1, kBaseLon, kBaseLat));
    data.nodes.insert(2, makeNode(2, kBaseLon, kBaseLat + metersToLat(20)));
    data.ways.insert(10, road(10, { 1, 2 }));

    const auto issues = osm::qa::checkTopology(data);
    QCOMPARE(issues.danglingCount, qint64(1));
    QVERIFY(!issues.dangling.first().confirmed);

    const auto cleaned = osm::cleaner::cleanTopology(data, issues);
    QVERIFY2(cleaned.report.ok(), qPrintable(cleaned.report.error));
    QCOMPARE(cleaned.report.snappedEndpoints, qint64(0));
    QCOMPARE(cleaned.report.skippedUnconfirmed, qint64(1));
    QCOMPARE(cleaned.data->ways.value(10).nodeIds, (QVector<qint64>{ 1, 2 }));
    QVERIFY(std::abs(cleaned.data->nodes.value(2).lat - (kBaseLat + metersToLat(20))) < 1e-9);
}

// 非道路路径（河道、围栏）即使端点贴着道路，也不该被拉到路上
void TstCleaner::skipsNonRoadWays()
{
    osm::OsmData data;
    data.nodes.insert(1, makeNode(1, kBaseLon, kBaseLat));
    data.nodes.insert(2, makeNode(2, kBaseLon, kBaseLat + metersToLat(35))); // 距下游道路 10 m
    data.nodes.insert(3, makeNode(3, kBaseLon, kBaseLat + metersToLat(45)));
    data.nodes.insert(4, makeNode(4, kBaseLon + metersToLon(10), kBaseLat + metersToLat(45)));
    data.ways.insert(10, makeWay(10, { 1, 2 },
                                 { tag(QStringLiteral("waterway"), QStringLiteral("stream")) }));
    data.ways.insert(20, road(20, { 3, 4 }));

    const auto issues = osm::qa::checkTopology(data);
    QVERIFY(issues.danglingCount >= 1);
    // 检查只看平面距离，所以河道端点会被判成「确认断链」——这正是清洗要克制的地方
    QVERIFY(issues.danglingConfirmedCount >= 1);

    const auto cleaned = osm::cleaner::cleanTopology(data, issues);
    QVERIFY2(cleaned.report.ok(), qPrintable(cleaned.report.error));
    QCOMPARE(cleaned.report.snappedEndpoints, qint64(0));
    QCOMPARE(cleaned.report.skippedNonRoad, qint64(1));
    QCOMPARE(cleaned.data->ways.value(10).nodeIds, (QVector<qint64>{ 1, 2 }));
    QCOMPARE(cleaned.data->ways.value(20).nodeIds, (QVector<qint64>{ 3, 4 }));
}

// 立交是最经典的误连场景：端点离桥面很近，但那条路在另一个高度层
void TstCleaner::skipsStackedTargets()
{
    osm::OsmData data = roadEndingUnderRing(true); // 环路带 bridge=yes

    const auto issues = osm::qa::checkTopology(data);
    QCOMPARE(issues.danglingCount, qint64(1));
    QVERIFY(issues.dangling.first().confirmed); // 检查只看平面距离，仍会判为确认断链

    const auto cleaned = osm::cleaner::cleanTopology(data, issues);
    QVERIFY2(cleaned.report.ok(), qPrintable(cleaned.report.error));
    QCOMPARE(cleaned.report.snappedEndpoints, qint64(0));
    // 桥面不进吸附网格，两个端点都找不到目标
    QCOMPARE(cleaned.report.unresolvedEndpoints, qint64(2));
    QCOMPARE(cleaned.data->ways.value(20).nodeIds, (QVector<qint64>{ 6, 7, 8, 9, 6 }));
    QVERIFY(std::abs(cleaned.data->nodes.value(3).lat - (kBaseLat + metersToLat(40))) < 1e-9);
}

// 悬挂的那条路自己就是桥：整条边按「立交」跳过，连吸附目标都不必找
void TstCleaner::skipsDanglingWayOnBridge()
{
    osm::OsmData data = roadEndingUnderRing(false);
    auto &way = data.ways[10];
    way.tags.append(tag(QStringLiteral("bridge"), QStringLiteral("yes")));

    const auto issues = osm::qa::checkTopology(data);
    const auto cleaned = osm::cleaner::cleanTopology(data, issues);

    QVERIFY2(cleaned.report.ok(), qPrintable(cleaned.report.error));
    QCOMPARE(cleaned.report.skippedStructured, qint64(1));
    QCOMPARE(cleaned.report.snappedEndpoints, qint64(0));
}

// 合并重复节点会把 [A, B] 变成零长度路径：这种路径必须删掉，关系里的成员
// 引用也要一起摘掉，否则导出的是指向空几何的成员
void TstCleaner::dropsWayMadeDegenerateByMerge()
{
    osm::OsmData data;
    data.nodes.insert(1, makeNode(1, kBaseLon, kBaseLat));
    data.nodes.insert(2, makeNode(2, kBaseLon, kBaseLat));
    data.ways.insert(10, road(10, { 1, 2 }));

    osm::Relation relation;
    relation.id = 900;
    relation.members = { { osm::RelationMember::Type::Way, 10, QStringLiteral("outer") } };
    data.relations.insert(900, relation);

    const auto issues = osm::qa::checkTopology(data);
    QCOMPARE(issues.duplicateGroupCount, qint64(1));

    osm::cleaner::CleanOptions options;
    options.snapDangling = false;
    const auto cleaned = osm::cleaner::cleanTopology(data, issues, options);

    QVERIFY2(cleaned.report.ok(), qPrintable(cleaned.report.error));
    QCOMPARE(cleaned.report.removedWays, qint64(1));
    QVERIFY(!cleaned.data->ways.contains(10));
    QVERIFY(cleaned.data->relations.value(900).members.isEmpty());
}

// 折叠相邻重复引用：并点之后 [A, B, A, A] 这类引用表不该原样留在数据里
void TstCleaner::foldsConsecutiveDuplicateReferences()
{
    osm::OsmData data;
    data.nodes.insert(1, makeNode(1, kBaseLon, kBaseLat));
    data.nodes.insert(2, makeNode(2, kBaseLon, kBaseLat)); // 与 1 重合
    data.nodes.insert(3, makeNode(3, kBaseLon, kBaseLat + metersToLat(20)));
    data.nodes.insert(4, makeNode(4, kBaseLon, kBaseLat + metersToLat(40)));
    data.ways.insert(10, road(10, { 1, 2, 3, 2, 4 }));

    const auto issues = osm::qa::checkTopology(data);

    osm::cleaner::CleanOptions options;
    options.snapDangling = false;
    const auto cleaned = osm::cleaner::cleanTopology(data, issues, options);

    QVERIFY2(cleaned.report.ok(), qPrintable(cleaned.report.error));
    // [1,2,3,2,4] →（2 并到 1）[1,1,3,1,4] →（折叠相邻）[1,3,1,4]
    const QVector<qint64> ids = cleaned.data->ways.value(10).nodeIds;
    QCOMPARE(ids, (QVector<qint64>{ 1, 3, 1, 4 }));
    for (int i = 1; i < ids.size(); ++i)
        QVERIFY(ids.at(i) != ids.at(i - 1));
}

// 汇总模式的数据没有要素，清洗必须报错而不是返回「零修复」
void TstCleaner::rejectsSummaryOnlyData()
{
    osm::OsmData data;
    data.summaryOnly = true;
    data.addNode(makeNode(1, kBaseLon, kBaseLat));
    data.addWay(road(10, { 1 }));

    const auto issues = osm::qa::checkTopology(data);
    QVERIFY(!issues.ok());

    const auto cleaned = osm::cleaner::cleanTopology(data, issues);
    QVERIFY(!cleaned.report.ok());
    QVERIFY(!cleaned.data);
}

// 检查报告本身失败时没有可信的问题清单，不能盲改数据
void TstCleaner::rejectsFailedReport()
{
    osm::OsmData data;
    data.nodes.insert(1, makeNode(1, kBaseLon, kBaseLat));

    osm::qa::TopologyReport broken;
    broken.error = QStringLiteral("检查已取消");

    const auto cleaned = osm::cleaner::cleanTopology(data, broken);
    QVERIFY(!cleaned.report.ok());
    QCOMPARE(cleaned.report.error, QStringLiteral("检查已取消"));
    QVERIFY(!cleaned.data);
}

// 取消：返回错误与非空 data 之外的任何东西都不该留下（调用方据此丢弃结果）
void TstCleaner::cancelReturnsNoData()
{
    osm::OsmData data;
    data.nodes.insert(1, makeNode(1, kBaseLon, kBaseLat));
    data.nodes.insert(2, makeNode(2, kBaseLon, kBaseLat + metersToLat(20)));
    data.ways.insert(10, road(10, { 1, 2 }));
    const auto issues = osm::qa::checkTopology(data);

    std::atomic_bool cancel{ true };
    const auto cleaned = osm::cleaner::cleanTopology(data, issues, {}, {}, &cancel);
    QVERIFY(!cleaned.report.ok());
    QCOMPARE(cleaned.report.error, QStringLiteral("清洗已取消"));
    QVERIFY(!cleaned.data);
}

// 输入报告被截断时必须如实透传：界面要靠这个标志提示「再运行一次」
void TstCleaner::propagatesTruncatedFlag()
{
    osm::OsmData data;
    data.nodes.insert(1, makeNode(1, kBaseLon, kBaseLat));
    data.nodes.insert(2, makeNode(2, kBaseLon, kBaseLat + metersToLat(20)));
    data.ways.insert(10, road(10, { 1, 2 }));

    osm::qa::TopologyOptions options;
    options.maxIssuesPerType = 1;
    auto issues = osm::qa::checkTopology(data, options);
    issues.truncated = true;

    const auto cleaned = osm::cleaner::cleanTopology(data, issues);
    QVERIFY2(cleaned.report.ok(), qPrintable(cleaned.report.error));
    QVERIFY(cleaned.report.truncated);
}

// 源数据必须保持只读语义：清洗只改内部副本，失败也好成功也好都不许动它
void TstCleaner::sourceIsNeverModified()
{
    osm::OsmData data = roadEndingUnderRing(false);
    const int nodesBefore = data.nodes.size();
    const int waysBefore = data.ways.size();
    const QVector<qint64> ringBefore = data.ways.value(20).nodeIds;

    const auto issues = osm::qa::checkTopology(data);
    const auto cleaned = osm::cleaner::cleanTopology(data, issues);
    QVERIFY2(cleaned.report.ok(), qPrintable(cleaned.report.error));

    QCOMPARE(data.nodes.size(), nodesBefore);
    QCOMPARE(data.ways.size(), waysBefore);
    QCOMPARE(data.ways.value(20).nodeIds, ringBefore);
    QVERIFY(cleaned.data.get() != &data);
}

QTEST_APPLESS_MAIN(TstCleaner)
#include "tst_cleaner.moc"
