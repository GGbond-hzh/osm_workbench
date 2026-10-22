// ============================================================================
// tst_topology.cpp —— 拓扑检查单元测试（Qt Test）
// 所属：tests（经 ctest 运行，链接 osm_core）
//
// 作用：覆盖三个检查项的判定与边界：悬挂边的「确认/待确认」两级判定、闭合
//       路径不参与、两端悬挂只报一条；孤立节点的标签与关系引用排除；重复节点
//       的分组、链式聚合与跨网格边界；以及汇总模式拒绝、取消生效、明细截断
//       不污染计数、选项开关。
// 思路：不依赖文件 IO，直接构造 OsmData 夹具（照 tst_stats 的做法）。坐标以
//       湖北一带的经纬度为原点，所有偏移量都写成「多少米」，由 metersToLat /
//       metersToLon 换算，使断言里的距离关系一眼可读。
// 调用：由 tests/CMakeLists.txt 注册为 ctest 用例。
// ============================================================================

#include "data/osm/element.h"
#include "data/osm/osmdata.h"
#include "algo/qa/topologycheck.h"

#include <QBuffer>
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

// 只打开指定的一项检查，避免其余检查项的问题混进断言
osm::qa::TopologyOptions only(osm::qa::IssueType type)
{
    osm::qa::TopologyOptions options;
    options.dangling = (type == osm::qa::IssueType::DanglingEdge);
    options.isolated = (type == osm::qa::IssueType::IsolatedNode);
    options.duplicate = (type == osm::qa::IssueType::DuplicateNode);
    return options;
}

// 数一行 CSV 的字段个数，识别双引号内的内容（双写的 "" 视为转义）。字段里的
// 逗号不该被算成列分隔符——这正是导出功能最容易被写错的地方
int countCsvFields(const QString &line)
{
    int fields = 1;
    bool inQuotes = false;
    for (int i = 0; i < line.size(); ++i) {
        const QChar c = line.at(i);
        if (c == QLatin1Char('"')) {
            if (inQuotes && i + 1 < line.size() && line.at(i + 1) == QLatin1Char('"'))
                ++i;
            else
                inQuotes = !inQuotes;
        } else if (c == QLatin1Char(',') && !inQuotes) {
            ++fields;
        }
    }
    return fields;
}

// 一条南北向的主干道 1-2-3，节点 1 与闭合环 1-7-8-1 相连（所以只有 3 号端点是
// 悬挂端点），返回装配好的数据集
osm::OsmData trunkRoadWithDanglingEnd()
{
    osm::OsmData data;
    data.nodes.insert(1, makeNode(1, kBaseLon, kBaseLat));
    data.nodes.insert(2, makeNode(2, kBaseLon, kBaseLat + metersToLat(20)));
    data.nodes.insert(3, makeNode(3, kBaseLon, kBaseLat + metersToLat(40)));
    data.nodes.insert(7, makeNode(7, kBaseLon - metersToLon(10), kBaseLat + metersToLat(10)));
    data.nodes.insert(8, makeNode(8, kBaseLon - metersToLon(10), kBaseLat - metersToLat(10)));
    data.ways.insert(10, makeWay(10, { 1, 2, 3 }, { tag(QStringLiteral("highway"),
                                                       QStringLiteral("residential")) }));
    // 闭合路径：首尾同节点，没有端点，不参与悬挂边判定；它的存在只是把节点 1
    // 的引用次数抬到 2，让问题集中在 3 号端点这一个变量上
    data.ways.insert(30, makeWay(30, { 1, 7, 8, 1 }));
    return data;
}

} // namespace

class TstTopology : public QObject
{
    Q_OBJECT
private slots:
    void duplicateAcrossTightQueryBoundaries();
    void danglingNearOtherRoadIsConfirmed();
    void legalDeadEndIsUnconfirmed();
    void bothEndsDanglingReportedOnce();
    void closedWayIsNotDangling();
    void isolatedNodeNeedsNoTagAndNoReference();
    void duplicateNodesAreGrouped();
    void chainedDuplicatesFormOneGroup();
    void duplicatesAcrossBucketCells();
    void truncationKeepsCountsComplete();
    void summaryOnlyDataIsRejected();
    void cancelStopsCheck();
    void disabledChecksAreSkipped();
    void confirmedCountIsReportedOverall();
    void csvListsEveryIssueWithBom();
};

// 端点在 15 m 内有别的道路却没接上 —— 判为确认断链
void TstTopology::danglingNearOtherRoadIsConfirmed()
{
    osm::OsmData data = trunkRoadWithDanglingEnd();
    // 一个闭合三角形，整体位于 3 号端点北侧 5 m 处，与主干道没有任何共享节点
    data.nodes.insert(4, makeNode(4, kBaseLon, kBaseLat + metersToLat(45)));
    data.nodes.insert(5, makeNode(5, kBaseLon + metersToLon(3), kBaseLat + metersToLat(46)));
    data.nodes.insert(6, makeNode(6, kBaseLon + metersToLon(3), kBaseLat + metersToLat(44)));
    data.ways.insert(20, makeWay(20, { 4, 5, 6, 4 }));

    const osm::qa::TopologyReport report =
        osm::qa::checkTopology(data, only(osm::qa::IssueType::DanglingEdge));

    QVERIFY2(report.ok(), qPrintable(report.error));
    QCOMPARE(report.danglingCount, qint64(1));
    QCOMPARE(report.dangling.size(), 1);
    QCOMPARE(report.dangling.first().id, qint64(10));
    QCOMPARE(report.dangling.first().relatedIds, QVector<qint64>{ 3 });
    QVERIFY(report.dangling.first().confirmed);
}

// 周边空旷的尽头路 —— 不当作错误，只标「待确认」
void TstTopology::legalDeadEndIsUnconfirmed()
{
    const osm::OsmData data = trunkRoadWithDanglingEnd();

    const osm::qa::TopologyReport report =
        osm::qa::checkTopology(data, only(osm::qa::IssueType::DanglingEdge));

    QVERIFY2(report.ok(), qPrintable(report.error));
    QCOMPARE(report.danglingCount, qint64(1));
    QCOMPARE(report.dangling.first().id, qint64(10));
    QCOMPARE(report.dangling.first().relatedIds, QVector<qint64>{ 3 });
    QVERIFY(!report.dangling.first().confirmed);
}

// 两端都断头的一条路径只记一条问题，两个端点都列出来
void TstTopology::bothEndsDanglingReportedOnce()
{
    osm::OsmData data;
    data.nodes.insert(1, makeNode(1, kBaseLon, kBaseLat));
    data.nodes.insert(2, makeNode(2, kBaseLon, kBaseLat + metersToLat(20)));
    data.nodes.insert(3, makeNode(3, kBaseLon, kBaseLat + metersToLat(40)));
    data.ways.insert(10, makeWay(10, { 1, 2, 3 }));

    const osm::qa::TopologyReport report =
        osm::qa::checkTopology(data, only(osm::qa::IssueType::DanglingEdge));

    QVERIFY2(report.ok(), qPrintable(report.error));
    QCOMPARE(report.danglingCount, qint64(1));
    QCOMPARE(report.dangling.first().relatedIds, (QVector<qint64>{ 1, 3 }));
    // 中间的节点 2 被引用两次（前后各一次），不是端点，不该出现在问题里
    QVERIFY(!report.dangling.first().relatedIds.contains(2));
}

// 闭合路径首尾同节点，没有端点，不该被报成悬挂边
void TstTopology::closedWayIsNotDangling()
{
    osm::OsmData data;
    data.nodes.insert(1, makeNode(1, kBaseLon, kBaseLat));
    data.nodes.insert(2, makeNode(2, kBaseLon, kBaseLat + metersToLat(20)));
    data.nodes.insert(3, makeNode(3, kBaseLon + metersToLon(20), kBaseLat));
    data.ways.insert(10, makeWay(10, { 1, 2, 3, 1 }));

    const osm::qa::TopologyReport report =
        osm::qa::checkTopology(data, only(osm::qa::IssueType::DanglingEdge));

    QVERIFY2(report.ok(), qPrintable(report.error));
    QCOMPARE(report.danglingCount, qint64(0));
}

// 带标签的游离节点是合法 POI；被关系引用的节点也不该算孤立
void TstTopology::isolatedNodeNeedsNoTagAndNoReference()
{
    osm::OsmData data;
    // 带标签且不被引用的 POI —— 排除
    data.nodes.insert(1, makeNode(1, kBaseLon, kBaseLat,
                                  { tag(QStringLiteral("amenity"), QStringLiteral("bench")) }));
    // 无标签但被路径引用 —— 排除
    data.nodes.insert(101, makeNode(101, kBaseLon, kBaseLat + metersToLat(10)));
    data.nodes.insert(105, makeNode(105, kBaseLon, kBaseLat + metersToLat(20)));
    // 无标签、不被路径引用，但被关系引用 —— 排除
    data.nodes.insert(103, makeNode(103, kBaseLon, kBaseLat + metersToLat(30)));
    // 无标签、不被任何东西引用 —— 报出
    data.nodes.insert(104, makeNode(104, kBaseLon, kBaseLat + metersToLat(40)));
    data.nodes.insert(102, makeNode(102, kBaseLon, kBaseLat + metersToLat(50)));

    data.ways.insert(10, makeWay(10, { 101, 105 }));

    osm::Relation relation;
    relation.id = 200;
    relation.members = { { osm::RelationMember::Type::Node, 103, QStringLiteral("admin_centre") } };
    data.relations.insert(200, relation);

    const osm::qa::TopologyReport report =
        osm::qa::checkTopology(data, only(osm::qa::IssueType::IsolatedNode));

    QVERIFY2(report.ok(), qPrintable(report.error));
    QCOMPARE(report.isolatedCount, qint64(2));
    QCOMPARE(report.isolated.size(), 2);
    // 结果按 id 升序，与 QHash 的遍历顺序无关
    QCOMPARE(report.isolated.at(0).id, qint64(102));
    QCOMPARE(report.isolated.at(1).id, qint64(104));
}

// 坐标完全重合的两个节点归为一组；1 m 外的第三个节点不并进来
void TstTopology::duplicateNodesAreGrouped()
{
    osm::OsmData data;
    data.nodes.insert(1, makeNode(1, kBaseLon, kBaseLat));
    data.nodes.insert(2, makeNode(2, kBaseLon, kBaseLat));
    data.nodes.insert(3, makeNode(3, kBaseLon, kBaseLat + metersToLat(1.0)));

    const osm::qa::TopologyReport report =
        osm::qa::checkTopology(data, only(osm::qa::IssueType::DuplicateNode));

    QVERIFY2(report.ok(), qPrintable(report.error));
    QCOMPARE(report.duplicateGroupCount, qint64(1));
    QCOMPARE(report.duplicateNodeCount, qint64(2));
    QCOMPARE(report.duplicates.size(), 1);
    QCOMPARE(report.duplicates.first().id, qint64(1));
    QCOMPARE(report.duplicates.first().relatedIds, QVector<qint64>{ 2 });
}

// A-B 0.4 m、B-C 0.4 m、A-C 0.8 m：首尾已超出阈值，但三者必须归成一组
// （只做两两比较的实现会把它拆成两条问题）
void TstTopology::chainedDuplicatesFormOneGroup()
{
    osm::OsmData data;
    data.nodes.insert(11, makeNode(11, kBaseLon, kBaseLat));
    data.nodes.insert(12, makeNode(12, kBaseLon, kBaseLat + metersToLat(0.4)));
    data.nodes.insert(13, makeNode(13, kBaseLon, kBaseLat + metersToLat(0.8)));

    const osm::qa::TopologyReport report =
        osm::qa::checkTopology(data, only(osm::qa::IssueType::DuplicateNode));

    QVERIFY2(report.ok(), qPrintable(report.error));
    QCOMPARE(report.duplicateGroupCount, qint64(1));
    QCOMPARE(report.duplicateNodeCount, qint64(3));
    QCOMPARE(report.duplicates.first().id, qint64(11));
    QCOMPARE(report.duplicates.first().relatedIds, (QVector<qint64>{ 12, 13 }));
}

// 两个节点相距仅 2 cm（阈值内）但落在相邻的网格格里 —— 必须靠查邻格找出来
void TstTopology::duplicatesAcrossBucketCells()
{
    osm::OsmData data;
    data.nodes.insert(21, makeNode(21, 114.3000999, kBaseLat));
    data.nodes.insert(22, makeNode(22, 114.3001001, kBaseLat));

    const osm::qa::TopologyReport report =
        osm::qa::checkTopology(data, only(osm::qa::IssueType::DuplicateNode));

    QVERIFY2(report.ok(), qPrintable(report.error));
    QCOMPARE(report.duplicateGroupCount, qint64(1));
    QCOMPARE(report.duplicateNodeCount, qint64(2));
}

// 明细被截断时计数仍然是全量：报告里说的「有几处问题」必须是真的
void TstTopology::truncationKeepsCountsComplete()
{
    osm::OsmData data;
    data.nodes.insert(1, makeNode(1, kBaseLon, kBaseLat));
    data.nodes.insert(2, makeNode(2, kBaseLon, kBaseLat + metersToLat(20)));
    data.nodes.insert(3, makeNode(3, kBaseLon + metersToLon(100), kBaseLat));
    data.nodes.insert(4, makeNode(4, kBaseLon + metersToLon(100), kBaseLat + metersToLat(20)));
    data.ways.insert(10, makeWay(10, { 1, 2 }));
    data.ways.insert(20, makeWay(20, { 3, 4 }));

    osm::qa::TopologyOptions options = only(osm::qa::IssueType::DanglingEdge);
    options.maxIssuesPerType = 1;
    const osm::qa::TopologyReport report = osm::qa::checkTopology(data, options);

    QVERIFY2(report.ok(), qPrintable(report.error));
    QCOMPARE(report.danglingCount, qint64(2)); // 两条路径各有一个悬挂端点
    QCOMPARE(report.dangling.size(), 1);       // 明细只留第一条
    QVERIFY(report.truncated);
    // 截断保留的是 id 最小的那条，结果与不截断时的前几条一致
    QCOMPARE(report.dangling.first().id, qint64(10));
}

// 汇总模式的数据没有要素，必须报错而不是给出「零问题」的假结论
void TstTopology::summaryOnlyDataIsRejected()
{
    osm::OsmData data;
    data.summaryOnly = true;
    data.addNode(makeNode(1, kBaseLon, kBaseLat));
    data.addWay(makeWay(10, { 1 }));

    const osm::qa::TopologyReport report = osm::qa::checkTopology(data);

    QVERIFY(!report.ok());
    QVERIFY(!report.error.isEmpty());
    QCOMPARE(report.issueCount(), qint64(0));
    QCOMPARE(report.scannedNodes, qint64(0));
    QCOMPARE(report.scannedWays, qint64(0));
}

void TstTopology::cancelStopsCheck()
{
    osm::OsmData data;
    data.nodes.insert(1, makeNode(1, kBaseLon, kBaseLat));
    data.nodes.insert(2, makeNode(2, kBaseLon, kBaseLat + metersToLat(20)));
    data.ways.insert(10, makeWay(10, { 1, 2 }));

    std::atomic_bool cancel{ true };
    const osm::qa::TopologyReport report = osm::qa::checkTopology(data, {}, {}, &cancel);

    QVERIFY(!report.ok());
    QCOMPARE(report.error, QStringLiteral("检查已取消"));
    QCOMPARE(report.issueCount(), qint64(0));
}

// 三项都关闭时立刻返回空报告，不报错
void TstTopology::disabledChecksAreSkipped()
{
    osm::OsmData data;
    data.nodes.insert(1, makeNode(1, kBaseLon, kBaseLat));
    data.nodes.insert(2, makeNode(2, kBaseLon, kBaseLat));

    osm::qa::TopologyOptions options;
    options.dangling = false;
    options.isolated = false;
    options.duplicate = false;
    const osm::qa::TopologyReport report = osm::qa::checkTopology(data, options);

    QVERIFY2(report.ok(), qPrintable(report.error));
    QCOMPARE(report.issueCount(), qint64(0));
}

// 「确认断链」的条数要按全量统计：明细被截断时也得给出真实比例
void TstTopology::confirmedCountIsReportedOverall()
{
    osm::OsmData data;
    data.nodes.insert(1, makeNode(1, kBaseLon, kBaseLat));
    data.nodes.insert(2, makeNode(2, kBaseLon, kBaseLat + metersToLat(20)));
    // 三条互不相连的短路径，端点全部悬挂且周边没有别的道路
    for (int i = 0; i < 3; ++i) {
        const double lon = kBaseLon + metersToLon(1000.0 * (i + 1));
        data.nodes.insert(10 + 2 * i, makeNode(10 + 2 * i, lon, kBaseLat));
        data.nodes.insert(11 + 2 * i, makeNode(11 + 2 * i, lon, kBaseLat + metersToLat(20)));
        data.ways.insert(100 + i, makeWay(100 + i, { 10 + 2 * i, 11 + 2 * i }));
    }
    // 再让其中一条的端点靠近一条闭合环（把它变成确认断链）
    data.nodes.insert(41, makeNode(41, kBaseLon + metersToLon(999.0), kBaseLat + metersToLat(25)));
    data.nodes.insert(42, makeNode(42, kBaseLon + metersToLon(1003.0), kBaseLat + metersToLat(25)));
    data.nodes.insert(43, makeNode(43, kBaseLon + metersToLon(1001.0), kBaseLat + metersToLat(35)));
    data.ways.insert(200, makeWay(200, { 41, 42, 43, 41 }));

    osm::qa::TopologyOptions options = only(osm::qa::IssueType::DanglingEdge);
    options.maxIssuesPerType = 2; // 明细只留两条，计数与判定比例仍应是全量
    const osm::qa::TopologyReport report = osm::qa::checkTopology(data, options);

    QVERIFY2(report.ok(), qPrintable(report.error));
    QCOMPARE(report.danglingCount, qint64(3));
    QCOMPARE(report.dangling.size(), 2);
    QVERIFY(report.truncated);
    QCOMPARE(report.danglingConfirmedCount, qint64(1));
    QCOMPARE(report.danglingCount - report.danglingConfirmedCount, qint64(2));
    // 留下来的必须是 id 最小的那两条，与 QHash 的遍历顺序无关
    QCOMPARE(report.dangling.at(0).id, qint64(100));
    QCOMPARE(report.dangling.at(1).id, qint64(101));
    // 路径 100 一头是合法尽头路（节点 10）、另一头才是真断链（节点 11 紧挨着
    // 那条闭合环）。两个端点都得复核，标记也要落在真正断开的那个上——
    // 只查第一个端点的话这条会被误判成「待确认」
    QCOMPARE(report.dangling.first().relatedIds, (QVector<qint64>{ 10, 11 }));
    QVERIFY(qAbs(report.dangling.first().lat - (kBaseLat + metersToLat(20))) < 1e-9);
}

// 导出的 CSV：带 UTF-8 BOM（Excel 认）、每条问题一行、字段内的逗号不破坏列
void TstTopology::csvListsEveryIssueWithBom()
{
    osm::OsmData data = trunkRoadWithDanglingEnd();
    // 一组重复节点，带标签以免同时被算作孤立节点，行数因此是可以数清的
    data.nodes.insert(30, makeNode(30, kBaseLon + metersToLon(500), kBaseLat,
                                   { tag(QStringLiteral("amenity"), QStringLiteral("bench")) }));
    data.nodes.insert(31, makeNode(31, kBaseLon + metersToLon(500), kBaseLat,
                                   { tag(QStringLiteral("amenity"), QStringLiteral("bench")) }));

    const osm::qa::TopologyReport report = osm::qa::checkTopology(data);

    QBuffer buffer;
    QVERIFY(buffer.open(QIODevice::WriteOnly));
    QString error;
    QVERIFY2(osm::qa::writeIssueCsv(report, buffer, &error), qPrintable(error));

    const QByteArray csv = buffer.data();
    QVERIFY(csv.startsWith("\xEF\xBB\xBF")); // UTF-8 BOM

    const QStringList lines =
        QString::fromUtf8(csv).split(QLatin1Char('\n'), Qt::SkipEmptyParts);
    // 表头 + 1 条悬挂边 + 1 组重复节点（孤立节点：全部节点都有引用或标签）
    QCOMPARE(lines.size(), 3);
    for (const QString &line : lines)
        QCOMPARE(countCsvFields(line), 7);
    // 说明文字里带中文逗号，必须被引号包住才不会被当成列分隔符
    QVERIFY(lines.at(1).contains(QStringLiteral("，附近无其他道路")));
    QVERIFY(lines.at(1).startsWith(QStringLiteral("\"悬挂边\",\"10\"")));
    QVERIFY(lines.at(2).startsWith(QStringLiteral("\"重复节点\",\"30\"")));
}


void TstTopology::duplicateAcrossTightQueryBoundaries()
{
    osm::OsmData data;
    data.addNode({1, 51, .000099, {}}); data.addNode({2, 51, .000101, {}});
    data.addNode({3, 51.000099, .01, {}}); data.addNode({4, 51.000101, .01, {}});
    data.addNode({5, -51, -.000099, {}}); data.addNode({6, -51, -.000101, {}});
    data.addNode({7, 85, .000099, {}}); data.addNode({8, 85, .000101, {}});
    osm::qa::TopologyOptions options; options.dangling = false; options.isolated = false;
    const auto report = osm::qa::checkTopology(data, options);
    QVERIFY(report.ok()); QCOMPARE(report.duplicateGroupCount, qint64(4)); QCOMPARE(report.duplicateNodeCount, qint64(8));
}

QTEST_APPLESS_MAIN(TstTopology)
#include "tst_topology.moc"
