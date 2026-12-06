#include "algo/qa/attributecheck.h"
#include "attributeworker.h"
#include "io/datacache.h"
#include "io/format/osmbinarywriter.h"
#include "support/cacheenvironment.h"
#include "ui/docks/attributedock.h"
#include <QComboBox>
#include <QFile>
#include <QLabel>
#include <QPlainTextEdit>
#include <QSignalSpy>
#include <QTabWidget>
#include <QTableView>
#include <QTemporaryDir>
#include <QtTest>

using namespace osm;
using namespace osm::qa;
class TstAttributes : public QObject {
    Q_OBJECT
private slots:
    void parsedCacheInvalidation();
    void nameRules();
    void classEvidenceAndExclusions();
    void directionsAndExceptions();
    void limitsCancellationAndInvalidData();
    void workerAndResultPanel();
};
static OsmData nodes()
{
    OsmData data;
    for (int i = 1; i <= 60; ++i) data.addNode({i, 30.0, 114 + i * .01, {}});
    data.finalizeBounds(); return data;
}
static const AttributeIssue *find(const AttributeReport &report, int type, qint64 id)
{
    for (const auto &item : report.details[type]) if (item.wayId == id) return &item;
    return nullptr;
}
void TstAttributes::nameRules()
{
    auto data = nodes();
    data.addWay({1, {1, 2}, {{"highway", "primary"}}});
    data.addWay({2, {1, 2}, {{"highway", "residential"}}});
    data.addWay({3, {1, 2}, {{"highway", "footway"}}});
    data.addWay({4, {1, 2}, {{"highway", "cycleway"}}});
    data.addWay({5, {1, 2}, {{"highway", "primary"}, {"ref", "G106"}}});
    data.addWay({6, {1, 2}, {{"highway", "primary"}, {"noname", "yes"}}});
    data.addWay({7, {1, 2}, {{"highway", "primary"}, {"name:zh", "测试路"}}});
    data.addWay({8, {1, 2}, {{"highway", "primary"}, {"name", "Main Street"}}});
    data.addWay({9, {1, 2}, {{"highway", "secondary"}, {"name", "  "}}});
    data.addWay({10, {1, 2}, {{"highway", "primary"}, {"name:en", "Main Street"}}});
    data.addWay({11, {1, 2}, {{"highway", "service"}, {"name", "Access"}}});
    data.addWay({12, {1, 2, 3, 1}, {{"highway", "primary"}, {"area", "yes"}}});
    data.addWay({13, {1, 2}, {{"highway", "primary"}, {"name:etymology", "A historic person"}}});
    const auto report = checkAttributes(data);
    QVERIFY(report.ok()); QCOMPARE(report.counts[0], qint64(6));
    QCOMPARE(find(report, 0, 13)->code, QString("missing_name"));
    QCOMPARE(find(report, 0, 1)->severity, AttributeSeverity::Error);
    QCOMPARE(find(report, 0, 2)->severity, AttributeSeverity::Warning);
    QCOMPARE(find(report, 0, 7)->code, QString("language_only_name"));
    QCOMPARE(find(report, 0, 10)->severity, AttributeSeverity::Info);
    QVERIFY(find(report, 0, 1)->startValid);
    QCOMPARE(find(report, 0, 1)->startLon, data.nodes[1].lon);
    for (auto id : {3, 4, 5, 6, 8, 11, 12}) QVERIFY(!find(report, 0, id));
    QCOMPARE(data.ways[1].tags.size(), 1); // read-only analysis
}
void TstAttributes::classEvidenceAndExclusions()
{
    auto data = nodes();
    data.addWay({100, {1, 2}, {{"highway", "primary"}, {"name", "A"}}});
    data.addWay({101, {3, 4}, {{"highway", "primary"}, {"name", "B"}}});
    data.addWay({102, {2, 3}, {}});
    data.addWay({103, {2, 3}, {{"building", "yes"}}});
    data.addWay({104, {2, 3}, {{"waterway", "stream"}}});
    data.addWay({105, {2, 3, 4, 2}, {}});
    data.addWay({106, {4, 5}, {{"highway", "unclassified"}}});
    data.addWay({107, {10, 11}, {{"name", "测试高速"}}});
    data.addWay({108, {12, 13}, {}}); // arbitrary line is not a road
    data.addWay({109, {14, 15}, {{"name", "Test Street"}}});
    data.addWay({110, {900, 901}, {{"name", "测试路"}}});
    data.addWay({111, {50, 51}, {{"highway", "road"}}});
    data.addWay({112, {20, 21}, {{"ref", "G106"}}});
    const auto report = checkAttributes(data);
    QVERIFY(report.ok()); QCOMPARE(report.counts[1], qint64(6));
    QCOMPARE(find(report, 1, 102)->suggestion, QString("primary"));
    QCOMPARE(find(report, 1, 107)->suggestion, QString("motorway"));
    QCOMPARE(find(report, 1, 109)->suggestion, QString("residential"));
    QCOMPARE(find(report, 1, 112)->suggestion, QString("primary"));
    for (auto id : {103, 104, 105, 106, 108}) QVERIFY(!find(report, 1, id));
    QVERIFY(!find(report, 1, 110)->locationValid);
    QVERIFY(find(report, 1, 110)->confidence <= .5);
    QVERIFY(find(report, 1, 102)->reason.contains("端点"));
    for (const auto &item : report.details[1]) QVERIFY(item.confidence >= 0 && item.confidence <= 1);
    QVERIFY(data.ways[102].tags.isEmpty());
}
void TstAttributes::directionsAndExceptions()
{
    auto data = nodes();
    const auto add = [&](qint64 id, QVector<qint64> ids, QString one, QString highway = "residential", QString junction = "", QString conditional = "") {
        Way w{id, ids, {{"highway", highway}, {"name", "Named Road"}}};
        if (!one.isEmpty()) w.tags.append({"oneway", one});
        if (!junction.isEmpty()) w.tags.append({"junction", junction});
        if (!conditional.isEmpty()) w.tags.append({"oneway:conditional", conditional});
        data.addWay(w);
    };
    add(10, {1, 2}, "yes"); add(11, {3, 2}, "yes"); // both enter node 2
    add(12, {4, 5}, "yes"); add(13, {5, 6}, "yes");
    add(14, {7, 8}, "yes"); add(15, {9, 8}, "-1"); // reverse makes chain continuous
    add(16, {10, 11, 12, 10}, "", "residential", "roundabout");
    add(17, {30, 31, 32, 30}, "yes"); // closed one-way is legal
    add(20, {13, 14}, "", "motorway"); // implied yes, no missing-tag error
    add(21, {15, 16}, "no", "motorway");
    add(22, {17, 18, 19, 17}, "no", "residential", "roundabout");
    add(23, {20, 21}, "forward");
    add(24, {22, 23}, "reversible"); add(25, {24, 25}, "alternating");
    add(26, {26, 27}, "no", "residential", "roundabout", "yes @ (Mo-Fr)");
    const auto report = checkAttributes(data);
    QVERIFY(report.ok()); QCOMPARE(report.counts[2], qint64(5));
    QCOMPARE(find(report, 2, 10)->relatedNode, qint64(2));
    QCOMPARE(find(report, 2, 11)->relatedNode, qint64(2));
    QCOMPARE(find(report, 2, 23)->severity, AttributeSeverity::Error);
    for (auto id : {12, 13, 14, 15, 16, 17, 20, 24, 25, 26}) QVERIFY(!find(report, 2, id));
}
void TstAttributes::limitsCancellationAndInvalidData()
{
    auto data = nodes();
    for (auto id : {30, 10, 20}) data.addWay({id, {1, 2}, {{"highway", "primary"}}});
    auto report = checkAttributes(data, {1});
    QCOMPARE(report.counts[0], qint64(3)); QCOMPARE(report.details[0].size(), 1);
    QCOMPARE(report.details[0].first().wayId, qint64(10)); QVERIFY(report.truncated[0]);
    report = checkAttributes(data, {0}); QCOMPARE(report.counts[0], qint64(3)); QVERIFY(report.details[0].isEmpty());
    QVERIFY(!checkAttributes(data, {-1}).ok());
    std::atomic_bool cancel{true}; QVERIFY(!checkAttributes(data, {}, {}, &cancel).ok());
    cancel = false;
    QVERIFY(!checkAttributes(data, {}, [&](double) { cancel = true; }, &cancel).ok());
    data.summaryOnly = true; QVERIFY(!checkAttributes(data).ok());
    QVERIFY(checkAttributes(OsmData{}).ok());
}
void TstAttributes::workerAndResultPanel()
{
    QTemporaryDir dir;
    auto data = nodes(); data.addWay({10, {1, 2}, {{"highway", "primary"}}});
    const auto path = dir.filePath("input.osmx");
    { QFile file(path); QVERIFY(file.open(QIODevice::WriteOnly)); osm::io::OsmBinaryWriter writer; QVERIFY(writer.write(file, data)); }
    AttributeWorker worker; worker.setSourceFile(path);
    QSignalSpy ok(&worker, &AttributeWorker::finished), progress(&worker, &AttributeWorker::progressChanged);
    std::shared_ptr<AttributeReport> report;
    connect(&worker, &AttributeWorker::finished, this, [&](std::shared_ptr<AttributeReport> result, double) { report = std::move(result); });
    worker.run(); QCOMPARE(ok.size(), 1); QVERIFY(report); QCOMPARE(report->counts[0], qint64(1));
    int previous = -1; for (const auto &args : progress) { QVERIFY(args[0].toInt() >= previous); previous = args[0].toInt(); } QCOMPARE(previous, 100);
    app::AttributeDock dock;
    dock.setReport(report, path, 20); dock.showType(AttributeType::RoadName);
    auto *view = dock.findChild<QTableView *>("AttributeResults0"); QVERIFY(view);
    QCOMPARE(view->model()->rowCount(), 1);
    QCOMPARE(view->model()->data(view->model()->index(0, 0)).toString(), QString("10"));
    QVERIFY(dock.findChild<QLabel *>("AttributeSummary")->text().contains("input.osmx"));
    QVERIFY(dock.findChild<QPlainTextEdit *>("AttributeDetail")->toPlainText().contains("name"));
    QSignalSpy focus(&dock, &app::AttributeDock::issueActivated);
    const auto index = view->model()->index(0, 0);
    QVERIFY(QMetaObject::invokeMethod(view, "doubleClicked", Qt::DirectConnection, Q_ARG(QModelIndex, index)));
    QCOMPARE(focus.size(), 1); QCOMPARE(focus[0][0].toDouble(), data.nodes[1].lon);
    dock.showType(AttributeType::Oneway);
    QCOMPARE(dock.findChild<QTabWidget *>("AttributeTabs")->currentIndex(), 2);
    dock.showType(AttributeType::RoadName);
    QVERIFY(dock.findChild<QPlainTextEdit *>("AttributeDetail")->toPlainText().contains("name"));
    auto mixed = std::make_shared<AttributeReport>(*report);
    auto second = mixed->details[0].first();
    second.severity = AttributeSeverity::Warning;
    second.wayId = 20;
    second.lon += 1;
    mixed->details[0].append(second);
    mixed->counts[0] += 1;
    dock.setReport(mixed, path);
    auto *severity = dock.findChild<QComboBox *>("AttributeSeverityFilter"); QVERIFY(severity);
    severity->setCurrentIndex(severity->findData(QString::number(int(AttributeSeverity::Warning))));
    QCOMPARE(view->model()->rowCount(), 1);
    const auto filtered = view->model()->index(0, 0);
    QCOMPARE(filtered.data().toString(), QString("20"));
    QSignalSpy preview(&dock, &app::AttributeDock::issuePreviewRequested);
    QVERIFY(QMetaObject::invokeMethod(view, "clicked", Qt::DirectConnection, Q_ARG(QModelIndex, filtered)));
    QCOMPARE(preview.size(), 1);
    QCOMPARE(preview.first().first().toDouble(), second.lon);
    QCOMPARE(focus.size(), 1);
    dock.setReport({}, {}); QCOMPARE(view->model()->rowCount(), 0);
    AttributeWorker cancelled; cancelled.setSourceFile(path); cancelled.cancel();
    QSignalSpy cancelledSpy(&cancelled, &AttributeWorker::failed); cancelled.run();
    QCOMPARE(cancelledSpy.size(), 1); QCOMPARE(cancelledSpy[0][0].toString(), QString("属性分析已取消"));
    AttributeWorker missing; missing.setSourceFile(dir.filePath("missing.osm"));
    QSignalSpy failure(&missing, &AttributeWorker::failed); missing.run(); QCOMPARE(failure.size(), 1);
}

void TstAttributes::parsedCacheInvalidation()
{
    if (!test_support::parsedDataCacheExpected())
        QSKIP("系统可用内存低于解析缓存阈值，缓存已主动停用");
    QTemporaryDir dir;
    const auto path = dir.filePath("cache.osmx");
    auto data = nodes();
    const auto write = [&] {
        QFile file(path);
        if (!file.open(QIODevice::WriteOnly)) return false;
        osm::io::OsmBinaryWriter writer;
        return writer.write(file, data);
    };
    QVERIFY(write());
    osm::io::discardParsedData();
    QString error; bool reused = true;
    const auto first = osm::io::loadAnalysisData(path, &error, {}, nullptr, {}, &reused);
    QVERIFY2(first, qPrintable(error)); QVERIFY(!reused);
    const auto hit = osm::io::loadAnalysisData(path, &error, {}, nullptr, {}, &reused);
    QVERIFY(reused); QCOMPARE(hit, first);
    data.addNode({999, 31, 115, {}}); QVERIFY(write());
    QVERIFY(!osm::io::cachedParsedData(path));
    const auto updated = osm::io::loadAnalysisData(path, &error, {}, nullptr, {}, &reused);
    QVERIFY(updated); QVERIFY(!reused); QVERIFY(updated != first); QVERIFY(updated->nodes.contains(999));
    std::atomic_bool cancel{false};
    QVERIFY(!osm::io::loadAnalysisData(path, &error, [&](double) { cancel = true; }, &cancel));
    QCOMPARE(osm::io::cachedParsedData(path), updated);
    osm::io::discardParsedData(path); QVERIFY(!osm::io::cachedParsedData(path));
}
QTEST_MAIN(TstAttributes)
#include "tst_attributes.moc"
