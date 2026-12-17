#include "algo/diff/osmdiff.h"
#include "io/datacache.h"
#include "io/format/osmbinarywriter.h"
#include "io/parser/osmparser.h"

#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QSet>
#include <QTemporaryDir>
#include <QtTest>
#include <algorithm>
#include <limits>

#ifdef Q_OS_WIN
#define NOMINMAX
#include <windows.h>
#include <psapi.h>
#endif

using namespace osm;
using namespace osm::diff;

class OsmDiffTest : public QObject {
    Q_OBJECT
private slots:
    void knownFilePair();
    void sameContentAndLocalIdentity();
    void availabilityAndReversedWay();
    void nestedRelationImpactsAndCycles();
    void cancelAndInvalidInput();
    void largeSnapshotPair();
};

void OsmDiffTest::knownFilePair()
{
    QString error;
    const auto before = io::loadAnalysisData(QFINDTESTDATA("data/diff-before.osm"), &error);
    QVERIFY2(before, qPrintable(error));
    const auto after = io::loadAnalysisData(QFINDTESTDATA("data/diff-after.osm"), &error);
    QVERIFY2(after, qPrintable(error));
    const auto result = compare(*before, *after);
    QVERIFY(result.ok());
    QCOMPARE(result.added, 1);
    QCOMPARE(result.removed, 1);
    QCOMPARE(result.modified, 6);
    QCOMPARE(result.directlyModified, 4);
    QCOMPARE(result.affectedOnly, 2);
    for (const auto &change : result.changes) {
        if (change.type == ElementType::Way && change.id == 1) {
            QVERIFY(change.reasons.testFlag(Reason::Tags));
            QVERIFY(change.reasons.testFlag(Reason::ReferencedGeometry));
        }
        if (change.type == ElementType::Relation && change.id == 10)
            QCOMPARE(change.reasons, Reasons(Reason::ReferencedGeometry));
    }
    const auto reversed = compare(*after, *before);
    QCOMPARE(reversed.added, result.removed);
    QCOMPARE(reversed.removed, result.added);
    QCOMPARE(reversed.modified, result.modified);
    QCOMPARE(compare(*before, *before, true).changes.size(), 0);
}

void OsmDiffTest::sameContentAndLocalIdentity()
{
    OsmData before, after;
    before.addNode({1, 30, 114, {{"name", "名称"}, {"amenity", "bench"}}, 23});
    after.addNode({1, 30, 114, {{"amenity", "bench"}, {"name", "名称"}}, 42});
    before.addNode({-1, 30, 114});
    after.addNode({-1, 30, 114});
    QCOMPARE(compare(before, after, true).changes.size(), 0);
    const auto unpaired = compare(before, after);
    QCOMPARE(unpaired.added, 1);
    QCOMPARE(unpaired.removed, 1);
    QCOMPARE(unpaired.modified, 0);
}

void OsmDiffTest::availabilityAndReversedWay()
{
    OsmData before, after;
    before.addNode({1, 30, 114});
    before.addNode({2, 31, 114});
    before.addWay({4, {1, 2}});
    before.addWay({5, {1, 3}});
    after = before;
    after.ways[4].nodeIds = {2, 1};
    after.addNode({3, 30, 115});
    const auto result = compare(before, after);
    QCOMPARE(result.changes.size(), 3);
    QCOMPARE(result.changes.at(1).reasons, Reasons(Reason::References));
    QCOMPARE(result.changes.at(2).reasons, Reasons(Reason::ReferenceAvailability));
    QCOMPARE(result.affectedOnly, 1);
}

void OsmDiffTest::nestedRelationImpactsAndCycles()
{
    using Type = RelationMember::Type;
    OsmData before;
    before.addNode({1, 30, 114});
    before.addNode({2, 30, 115});
    before.addWay({3, {1, 2}});
    before.addRelation({10, {{Type::Way, 3, {}}}});
    before.addRelation({20, {{Type::Relation, 10, {}}, {Type::Relation, 30, {}}}});
    before.addRelation({30, {{Type::Relation, 20, {}}}});
    before.addRelation({40, {}});
    before.addRelation({50, {{Type::Relation, 40, {}}}});
    OsmData after = before;
    after.nodes[2].lat = 31;
    after.relations[20].tags.append(Tag{"name", "Direct and inherited"});
    after.relations[40].tags.append(Tag{"name", "Tag only"});

    const auto check = [](const Report &report) {
        QVERIFY(report.ok());
        QHash<qint64, Reasons> reasons;
        for (const auto &change : report.changes) {
            if (change.type == ElementType::Relation)
                reasons.insert(change.id, change.reasons);
        }
        QCOMPARE(reasons.size(), 4);
        QCOMPARE(reasons.value(10), Reasons(Reason::ReferencedGeometry));
        QCOMPARE(reasons.value(20), Reason::Tags | Reason::NestedMemberImpact);
        QCOMPARE(reasons.value(30), Reasons(Reason::NestedMemberImpact));
        QCOMPARE(reasons.value(40), Reasons(Reason::Tags));
        QVERIFY(!reasons.contains(50));
        QCOMPARE(report.modified, 6);
        QCOMPARE(report.directlyModified, 3);
        QCOMPARE(report.affectedOnly, 3);
    };
    check(compare(before, after));
    check(compare(after, before));
    QVERIFY(compare(before, before).changes.isEmpty());
}

void OsmDiffTest::cancelAndInvalidInput()
{
    OsmData before, after;
    for (int i = 1; i <= 5000; ++i)
        before.addNode({i, 30, 114});
    std::atomic_bool cancelled{false};
    const auto result = compare(before, after, false, &cancelled, [&](double) { cancelled = true; });
    QVERIFY(result.cancelled);
    QVERIFY(result.changes.isEmpty());
    after.addNode({1, 30, 100000});
    QVERIFY(!compare(before, after).ok());
    after.clear();
    after.summaryOnly = true;
    QVERIFY(!compare(before, after).ok());
}

void OsmDiffTest::largeSnapshotPair()
{
    const QString source = qEnvironmentVariable("OSM_DIFF_BENCHMARK_PBF");
    if (source.isEmpty())
        QSKIP("Set OSM_DIFF_BENCHMARK_PBF to exercise the real-data run.");
    QTemporaryDir temp(qEnvironmentVariable("OSM_DIFF_BENCHMARK_DIR", QDir::tempPath()) + "/diff-XXXXXX");
    QVERIFY(temp.isValid());
    if (qEnvironmentVariableIsSet("OSM_DIFF_BENCHMARK_KEEP")) {
        temp.setAutoRemove(false);
        qInfo() << "fixture_directory" << temp.path();
    }
    const auto beforePath = temp.filePath("before.osmx");
    const auto afterPath = temp.filePath("after.osmx");
    qint64 xmlNodes = 0;
    const bool geometryHeavy = qEnvironmentVariableIsSet("OSM_DIFF_BENCHMARK_GEOMETRY");
    QSet<qint64> movedIds;
    const auto extra = std::numeric_limits<qint64>::max();
    QString error;
    {
        OsmData data;
        QFile input(source);
        QVERIFY2(input.open(QIODevice::ReadOnly), qPrintable(input.errorString()));
        const auto parser = OsmParser::createForPath(source);
        QVERIFY(parser);
        QVERIFY2(parser->parse(input, data, &error), qPrintable(error));
        QVERIFY(!data.nodes.isEmpty());
        xmlNodes = data.nodes.size();
        const auto write = [&](const QString &path) {
            QFile file(path);
            return file.open(QIODevice::WriteOnly) && io::OsmBinaryWriter{}.write(file, data, &error);
        };
        QVERIFY2(write(beforePath), qPrintable(error));
        QVERIFY(!data.nodes.contains(extra));
        data.addNode({extra, 30, 114, {{"amenity", "bench"}}});
        const auto chosen = std::min_element(data.ways.cbegin(), data.ways.cend(),
            [](const Way &a, const Way &b) { return a.id < b.id; });
        QVERIFY(chosen != data.ways.cend());
        data.ways[chosen->id].tags.append(Tag{"g1:benchmark", "modified"});
        if (geometryHeavy) {
            for (auto it = data.nodes.begin(); it != data.nodes.end(); ++it) {
                if ((it.key() & 63) == 0 && it->lat < 89.9999) {
                    it->lat += 0.00002;
                    movedIds.insert(it.key());
                }
            }
            QVERIFY(!movedIds.isEmpty());
        }
        if (qEnvironmentVariableIsSet("OSM_DIFF_BENCHMARK_DENSE")) {
            for (auto it = data.ways.begin(); it != data.ways.end(); ++it)
                it->tags.append(Tag{"g1:benchmark-density", "changed"});
        }
        QVERIFY2(write(afterPath), qPrintable(error));
    }
    const auto beforeBytes = QFileInfo(beforePath).size();
    const auto afterBytes = QFileInfo(afterPath).size();
    QVERIFY(beforeBytes > 100'000'000);
    QVERIFY(afterBytes > 100'000'000);
    QElapsedTimer timer;
    timer.start();
    const auto before = io::loadAnalysisData(beforePath, &error);
    QVERIFY2(before, qPrintable(error));
    const auto firstMs = timer.restart();
    const auto after = io::loadAnalysisData(afterPath, &error);
    QVERIFY2(after, qPrintable(error));
    const auto secondMs = timer.restart();
    const auto report = compare(*before, *after);
    const auto compareMs = timer.elapsed();
    QVERIFY2(report.ok(), qPrintable(report.error));
    QCOMPARE(report.added, 1);
    QCOMPARE(report.removed, 0);
    if (geometryHeavy) {
        qsizetype moved = 0;
        qsizetype affectedWays = 0;
        qsizetype affectedRelations = 0;
        for (const auto &change : report.changes) {
            if (change.type == ElementType::Node && change.reasons.testFlag(Reason::Coordinates)) {
                QVERIFY(movedIds.contains(change.id));
                ++moved;
            } else if (change.reasons.testAnyFlags(Reason::ReferencedGeometry | Reason::NestedMemberImpact)) {
                if (change.type == ElementType::Way)
                    ++affectedWays;
                else if (change.type == ElementType::Relation)
                    ++affectedRelations;
            }
        }
        const auto expectedWays = std::count_if(before->ways.cbegin(), before->ways.cend(), [&](const Way &way) {
            return std::any_of(way.nodeIds.cbegin(), way.nodeIds.cend(),
                [&](qint64 id) { return movedIds.contains(id); });
        });
        QCOMPARE(moved, movedIds.size());
        QCOMPARE(affectedWays, expectedWays);
        QVERIFY(affectedWays > 0);
        qInfo() << "moved_nodes" << moved << "geometry_ways" << affectedWays
                << "affected_relations" << affectedRelations;
    } else {
        const auto expected = qEnvironmentVariableIsSet("OSM_DIFF_BENCHMARK_DENSE") ? before->ways.size() : 1;
        QCOMPARE(report.modified, expected);
    }
    qint64 peakWorkingSet = -1;
#ifdef Q_OS_WIN
    PROCESS_MEMORY_COUNTERS counters{};
    if (GetProcessMemoryInfo(GetCurrentProcess(), &counters, sizeof(counters)))
        peakWorkingSet = counters.PeakWorkingSetSize;
#endif
    qInfo() << "nodes" << xmlNodes << "bytes" << beforeBytes << afterBytes
            << "read_ms" << firstMs << secondMs << "compare_ms" << compareMs
            << "peak_working_set_bytes" << peakWorkingSet << "changes" << report.changes.size();
    io::discardParsedData();
}

QTEST_GUILESS_MAIN(OsmDiffTest)
#include "tst_osmdiff.moc"
