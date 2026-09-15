#include "model/osmdata.h"
#include "stats/osmstats.h"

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

QTEST_APPLESS_MAIN(TstStats)
#include "tst_stats.moc"
