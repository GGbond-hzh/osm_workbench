// ============================================================================
// tst_attributeclean.cpp —— 道路属性安全清洗测试
// ============================================================================

#include "algo/cleaner/attributeclean.h"

#include <QtTest>

using namespace osm;

namespace {
QString tagValue(const Way &way, const QString &key)
{
    for (const Tag &tag : way.tags)
        if (tag.key == key)
            return tag.value;
    return {};
}
}

class TstAttributeClean : public QObject
{
    Q_OBJECT
private slots:
    void cleansDeterministicAttributes();
};

void TstAttributeClean::cleansDeterministicAttributes()
{
    OsmData data;
    data.addWay({1, {1, 2}, {{"highway", "residential"}, {"name:en", "Translated Road"}}});
    data.addWay({2, {2, 3}, {{"highway", "residential"}, {"name", "Invalid"}, {"oneway", "sometimes"}}});
    data.addWay({3, {3, 4, 3}, {{"highway", "residential"}, {"name", "Roundabout"},
                                {"junction", "roundabout"}, {"oneway", "no"}}});
    data.addWay({4, {4, 5}, {{"highway", "motorway"}, {"name", "Motorway"}, {"oneway", "no"}}});
    data.addWay({5, {5, 6}, {{"highway", "residential"}}});

    osm::qa::AttributeReport report;
    report.scannedWays = 5;
    report.roadWays = 5;
    report.nameChecked = 5;
    report.onewayChecked = 5;
    report.counts[0] = 2;
    report.counts[2] = 3;
    const auto addIssue = [](QVector<osm::qa::AttributeIssue> &issues,
                            qint64 wayId, const QString &code) {
        osm::qa::AttributeIssue issue;
        issue.wayId = wayId;
        issue.code = code;
        issues.append(issue);
    };
    addIssue(report.details[0], 1, QStringLiteral("language_only_name"));
    addIssue(report.details[0], 5, QStringLiteral("missing_name"));
    addIssue(report.details[2], 2, QStringLiteral("oneway_review"));
    addIssue(report.details[2], 3, QStringLiteral("oneway_review"));
    addIssue(report.details[2], 4, QStringLiteral("oneway_review"));

    const auto stats = cleaner::cleanAttributesInPlace(data, report);
    QVERIFY2(stats.ok(), qPrintable(stats.error));
    QCOMPARE(tagValue(data.ways.value(1), "name"), QString("Translated Road"));
    QVERIFY(tagValue(data.ways.value(2), "oneway").isEmpty());
    QVERIFY(tagValue(data.ways.value(3), "oneway").isEmpty());
    QCOMPARE(tagValue(data.ways.value(4), "oneway"), QString("yes"));
    QVERIFY(tagValue(data.ways.value(5), "name").isEmpty());
    QCOMPARE(stats.promotedMultilingualNames, qint64(1));
    QCOMPARE(stats.normalizedOnewayTags, qint64(1));
    QCOMPARE(stats.roundaboutOnewayFixed, qint64(1));
    QCOMPARE(stats.motorwayOnewayFixed, qint64(1));
    QCOMPARE(stats.unresolvedMissingNames, qint64(1));
}

QTEST_MAIN(TstAttributeClean)
#include "tst_attributeclean.moc"
