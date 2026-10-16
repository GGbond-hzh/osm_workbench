// ============================================================================
// tst_stats.cpp —— 统计层单元测试（Qt Test）
// 所属：tests（经 ctest 运行，链接 osm_core）
//
// 作用：覆盖元素计数、空数据零值、标签分布按 count 降序、同 count 按 key
//       升序、以及 summaryOnly 与全量模式统计结果等价。
// 思路：构造小规模内存数据，直接断言 computeStats() 的输出。
// 调用：由 tests/CMakeLists.txt 注册为 ctest 用例。
// ============================================================================

#include "data/osm/osmdata.h"
#include "algo/stats/osmstats.h"

#include <QtTest>

using QL1S = QLatin1String;

namespace {

osm::OsmData makeTaggedData()
{
    osm::OsmData data;
    osm::Node n1;
    n1.id = 1;
    n1.tags = {{QStringLiteral("amenity"), QStringLiteral("cafe")}};
    data.nodes.insert(1, n1);

    osm::Node n2;
    n2.id = 2;
    n2.tags = {{QStringLiteral("amenity"), QStringLiteral("school")},
               {QStringLiteral("name"), QStringLiteral("测试学校")}};
    data.nodes.insert(2, n2);

    osm::Way w;
    w.id = 10;
    w.tags = {{QStringLiteral("highway"), QStringLiteral("residential")}};
    data.ways.insert(10, w);

    osm::Relation r;
    r.id = 100;
    r.tags = {{QStringLiteral("amenity"), QStringLiteral("park")}};
    data.relations.insert(100, r);
    return data;
}

} // namespace

class TstStats : public QObject
{
    Q_OBJECT
private slots:
    void countsElements();
    void emptyDataGivesZeroStats();
    void tagCountsSortedDescending();
    void tieBreaksByKey();
    void summaryOnlyKeepsEquivalentStats();
};

void TstStats::countsElements()
{
    const osm::OsmStats stats = osm::computeStats(makeTaggedData());
    QCOMPARE(stats.nodeCount, qint64(2));
    QCOMPARE(stats.wayCount, qint64(1));
    QCOMPARE(stats.relationCount, qint64(1));
}

void TstStats::emptyDataGivesZeroStats()
{
    const osm::OsmStats stats = osm::computeStats(osm::OsmData{});
    QCOMPARE(stats.nodeCount, qint64(0));
    QCOMPARE(stats.wayCount, qint64(0));
    QCOMPARE(stats.relationCount, qint64(0));
    QVERIFY(stats.tagKeyCounts.isEmpty());
}

void TstStats::tagCountsSortedDescending()
{
    const osm::OsmStats stats = osm::computeStats(makeTaggedData());
    QCOMPARE(stats.tagKeyCounts.size(), 3);
    QCOMPARE(stats.tagKeyCounts[0].key, QStringLiteral("amenity"));
    QCOMPARE(stats.tagKeyCounts[0].count, qint64(3));
    QCOMPARE(stats.tagKeyCounts[1].key, QStringLiteral("highway"));
    QCOMPARE(stats.tagKeyCounts[1].count, qint64(1));
    QCOMPARE(stats.tagKeyCounts[2].key, QStringLiteral("name"));
    QCOMPARE(stats.tagKeyCounts[2].count, qint64(1));
}

void TstStats::tieBreaksByKey()
{
    // highway 与 name 同为 1 次，按 key 升序：highway 在前
    const osm::OsmStats stats = osm::computeStats(makeTaggedData());
    QVERIFY(stats.tagKeyCounts[1].key < stats.tagKeyCounts[2].key);
}

void TstStats::summaryOnlyKeepsEquivalentStats()
{
    osm::OsmData data;
    data.summaryOnly = true;
    osm::Node node;
    node.id = 1;
    node.tags = {{QStringLiteral("name"), QStringLiteral("node")}};
    osm::Way way;
    way.id = 2;
    way.tags = {{QStringLiteral("highway"), QStringLiteral("service")},
                {QStringLiteral("name"), QStringLiteral("way")}};
    data.addNode(node);
    data.addWay(way);

    const osm::OsmStats stats = osm::computeStats(data);
    QVERIFY(data.nodes.isEmpty());
    QCOMPARE(stats.nodeCount, qint64(1));
    QCOMPARE(stats.wayCount, qint64(1));
    QCOMPARE(stats.tagKeyCounts[0].key, QStringLiteral("name"));
    QCOMPARE(stats.tagKeyCounts[0].count, qint64(2));
}

QTEST_APPLESS_MAIN(TstStats)
#include "tst_stats.moc"
