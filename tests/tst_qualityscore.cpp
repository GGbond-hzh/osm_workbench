#include "algo/qa/qualityscore.h"
#include "algo/qa/qualityreport.h"
#include "algo/cleaner/topologyclean.h"
#include "io/parser/xmlparser.h"
#include "io/format/osmbinaryreader.h"
#include "io/format/osmbinarywriter.h"
#include "io/format/osmjsonexporter.h"
#include <QBuffer>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonArray>
#include <QTemporaryDir>
#include <QFile>
#include <QProcess>
#include <QDir>
#include <QtTest>
#include <limits>
#include <cmath>
#include <algorithm>

class TstQualityScore : public QObject {
    Q_OBJECT
    const QDateTime now = QDateTime::fromString(QStringLiteral("2026-10-31T00:00:00Z"), Qt::ISODate);
    osm::OsmData sample() const {
        osm::OsmData data;
        osm::Node a; a.id = 1; a.lat = 30; a.lon = 114; a.timestampMs = now.toMSecsSinceEpoch();
        osm::Node b = a; b.id = 2; b.lon = 114.01;
        osm::Way way; way.id = 3; way.nodeIds = {1, 2}; way.timestampMs = a.timestampMs;
        way.tags = {{QStringLiteral("highway"), QStringLiteral("residential")}, {QStringLiteral("name"), QStringLiteral("测试路")}};
        data.addNode(a); data.addNode(b); data.addWay(way);
        return data;
    }
    osm::qa::QualityReport score(const osm::OsmData &data, int details = 0) const {
        osm::qa::TopologyOptions t; t.maxIssuesPerType = details;
        osm::qa::AttributeOptions a; a.maxDetailsPerType = details;
        osm::qa::QualityOptions options; options.evaluatedAt = now;
        return osm::qa::scoreQuality(data, osm::qa::checkTopology(data, t), osm::qa::checkAttributes(data, a), options);
    }
private slots:
    void referenceDiagnosticSamplesAreStableAcrossTraversalOrder() {
        osm::Relation relation; relation.id = 5;
        for (int id = 129; id >= 100; --id)
            relation.members.append({osm::RelationMember::Type::Node, id, {}});
        auto first = sample(); first.addRelation(relation);
        const auto a = score(first);
        std::reverse(relation.members.begin(), relation.members.end());
        auto second = sample(); second.addRelation(relation);
        const auto b = score(second);
        QVERIFY(a.ok()); QVERIFY(b.ok());
        QCOMPARE(a.referenceChecks[1].missing, qint64(30));
        QCOMPARE(a.referenceChecks[1].missingSamples.size(), 20);
        QCOMPARE(a.referenceChecks[1].missingSamples, b.referenceChecks[1].missingSamples);
        for (int i = 0; i < 20; ++i) {
            QCOMPARE(a.referenceChecks[1].missingSamples[i][0], qint64(5));
            QCOMPARE(a.referenceChecks[1].missingSamples[i][1], qint64(100 + i));
        }
        QCOMPARE(a.total, b.total);
    }
    void referenceDiagnosticsKeepFullCountsAndBoundSamples() {
        auto data = sample();
        for (int i = 0; i < 30; ++i) data.ways[3].nodeIds.append(99);
        osm::Relation relation; relation.id = 5;
        relation.members = {{osm::RelationMember::Type::Node, 77, {}},
            {osm::RelationMember::Type::Node, 77, {}}, {osm::RelationMember::Type::Node, 1, {}},
            {osm::RelationMember::Type::Way, 999, {}}, {osm::RelationMember::Type::Way, 3, {}},
            {osm::RelationMember::Type::Relation, 9007199254740993LL, {}},
            {osm::RelationMember::Type::Relation, 5, {}}};
        data.addRelation(relation);
        const auto result = score(data); QVERIFY(result.ok());
        const qint64 checked[]{32, 3, 2, 2}, missing[]{30, 2, 1, 1};
        qint64 totalChecked = 0, totalMissing = 0;
        for (int i = 0; i < 4; ++i) {
            QCOMPARE(result.referenceChecks[i].checked, checked[i]);
            QCOMPARE(result.referenceChecks[i].missing, missing[i]);
            QCOMPARE(result.referenceChecks[i].missingSamples.size(), qMin<qint64>(20, missing[i]));
            totalChecked += checked[i]; totalMissing += missing[i];
        }
        QCOMPARE(result.dimensions[0].metrics[0].checked, totalChecked);
        QCOMPARE(result.dimensions[0].metrics[0].failed, totalMissing);
        QCOMPARE(result.referenceChecks[0].missingSamples[0][0], qint64(3));
        QCOMPARE(result.referenceChecks[0].missingSamples[0][1], qint64(99));
        const auto diagnostic = osm::qa::qualityReportJson(result, {}).value("current").toObject()
            .value("referenceDiagnostics").toObject();
        QVERIFY(!diagnostic.value("causeVerified").toBool(true));
        const auto categories = diagnostic.value("categories").toArray();
        QVERIFY(categories[0].toObject().value("samplesTruncated").toBool());
        QVERIFY(!categories[3].toObject().value("samplesTruncated").toBool(true));
        QCOMPARE(categories[3].toObject().value("missingSamples").toArray()[0].toObject()
            .value("targetId").toString(), QStringLiteral("9007199254740993"));
        const auto perfect = score(sample());
        for (const auto &check : perfect.referenceChecks) {
            QCOMPARE(check.missing, qint64(0)); QVERIFY(check.missingSamples.isEmpty());
        }
    }
    void cliFixedEvaluationTime() {
        QTemporaryDir dir; QVERIFY(dir.isValid());
        const auto input = dir.filePath("dated.osm"), path = dir.filePath("report.json");
        QFile source(input); QVERIFY(source.open(QIODevice::WriteOnly));
        const QByteArray xml = R"(<osm><node id="1" lat="30" lon="114" timestamp="2025-10-31T00:00:00Z"/></osm>)";
        QCOMPARE(source.write(xml), qint64(xml.size())); source.close();
        QString cli = QDir(QCoreApplication::applicationDirPath()).filePath("osm_cli");
#ifdef Q_OS_WIN
        cli += ".exe";
#endif
        QProcess process; process.setProgram(cli);
        QByteArray bytes;
        for (const auto &at : {QStringLiteral("2026-10-31T00:00:00Z"), QStringLiteral("2026-10-31T08:00:00+08:00")}) {
            process.setArguments({input, "--quality-at", at, "--quality-report", path});
            process.start(); QVERIFY(process.waitForFinished(10000));
            QVERIFY2(process.exitCode() == 0, process.readAllStandardError().constData());
            QFile report(path); QVERIFY(report.open(QIODevice::ReadOnly)); const auto result = report.readAll();
            if (!bytes.isEmpty()) QCOMPARE(result, bytes); // Identical instant gives identical output.
            bytes = result;
            const auto current = QJsonDocument::fromJson(bytes).object().value("current").toObject();
            QCOMPARE(current.value("evaluatedAtUtc").toString(), QStringLiteral("2026-10-31T00:00:00.000Z"));
            QCOMPARE(current.value("dimensions").toArray()[3].toObject().value("score").toDouble(), 50.0);
        }
        for (const auto &at : {QString(), QStringLiteral("2026-10-31"), QStringLiteral("2026-10-31T00:00:00"),
                QStringLiteral("2026-02-30T00:00:00Z"), QStringLiteral("2026-10-31T00:00:00+99:00"),
                QStringLiteral("2026-10-31T00:00:00+00:99"), QStringLiteral("2026-10-31T24:00:00Z")}) {
            process.setArguments({input, "--quality-at", at, "--quality-report", path});
            process.start(); QVERIFY(process.waitForFinished(10000)); QCOMPARE(process.exitCode(), 2);
            QFile report(path); QVERIFY(report.open(QIODevice::ReadOnly)); QCOMPARE(report.readAll(), bytes);
        }
        process.setArguments({input, "--quality-at", "2026-10-31T00:00:00.123Z"});
        process.start(); QVERIFY(process.waitForFinished(10000)); QCOMPARE(process.exitCode(), 0);
        QVERIFY(process.readAllStandardOutput().contains("2026-10-31T00:00:00")); // Option alone requests scoring.
        QVERIFY(source.open(QIODevice::ReadOnly)); QCOMPARE(source.readAll(), xml);
    }
    void cliProfilesAndValidation() {
        QTemporaryDir dir; QVERIFY(dir.isValid());
        const auto input = dir.filePath(QStringLiteral("测试.osm"));
        QFile source(input); QVERIFY(source.open(QIODevice::WriteOnly));
        const QByteArray xml = R"(<osm><node id="1" lat="30" lon="114"/><node id="2" lat="30" lon="115"/>
            <way id="3"><nd ref="1"/><nd ref="2"/><tag k="highway" v="residential"/><tag k="ref" v="G1"/></way></osm>)";
        QCOMPARE(source.write(xml), qint64(xml.size())); source.close();
        QString cli = QDir(QCoreApplication::applicationDirPath()).filePath(QStringLiteral("osm_cli"));
#ifdef Q_OS_WIN
        cli += QStringLiteral(".exe");
#endif
        const auto path = dir.filePath(QStringLiteral("report.json"));
        QProcess process; process.setProgram(cli);
        process.setArguments({input, "--quality-profile", "roads", "--quality-required", "name|ref;maxspeed",
            "--quality-weights", "1,2,3,4", "--quality-half-life-days", "730", "--quality-age-bins", "30,365",
            "--quality-report", path});
        process.start(); QVERIFY(process.waitForFinished(10000));
        QVERIFY2(process.exitCode() == 0, process.readAllStandardError().constData());
        QFile report(path); QVERIFY(report.open(QIODevice::ReadOnly)); const auto bytes = report.readAll(); report.close();
        const auto current = QJsonDocument::fromJson(bytes).object().value("current").toObject();
        QCOMPARE(current.value("profileElementCount").toInteger(), qint64(1));
        QCOMPARE(current.value("freshnessHalfLifeDays").toDouble(), 730.0);
        QCOMPARE(current.value("ageDistribution").toObject().value("recentDays").toDouble(), 30.0);
        const auto metrics = current.value("dimensions").toArray()[0].toObject().value("metrics").toArray();
        QCOMPARE(metrics[1].toObject().value("failed").toInteger(), qint64(0));
        QCOMPARE(metrics[2].toObject().value("failed").toInteger(), qint64(1));
        process.setArguments({input, "--quality-weights", "1,2", "--quality-report", path});
        process.start(); QVERIFY(process.waitForFinished(10000)); QCOMPARE(process.exitCode(), 2);
        QVERIFY(report.open(QIODevice::ReadOnly)); QCOMPARE(report.readAll(), bytes); report.close();
        process.setArguments({input, "--quality-profile", "unknown"});
        process.start(); QVERIFY(process.waitForFinished(10000)); QCOMPARE(process.exitCode(), 2);
        QVERIFY(source.open(QIODevice::ReadOnly)); QCOMPARE(source.readAll(), xml);
    }
    void businessProfilesAndRules() {
        auto data = sample();
        osm::Node building; building.id = 10; building.lat = 31; building.lon = 115;
        building.tags = {{"building", "yes"}, {"addr:housenumber", "12"}, {"addr:place", "村庄"}};
        data.addNode(building);
        osm::Node poi = building; poi.id = 11; poi.lon = 116;
        poi.tags = {{"amenity", "school"}, {"highway", "traffic_signals"}}; data.addNode(poi);
        const auto run = [&](osm::qa::QualityOptions options) {
            options.evaluatedAt = now;
            return osm::qa::scoreQuality(data, osm::qa::checkTopology(data), osm::qa::checkAttributes(data), options);
        };
        auto options = osm::qa::qualityPreset(osm::qa::QualityProfile::Roads);
        auto report = run(options); QVERIFY(report.ok()); QCOMPARE(report.profileElementCount, qint64(1));
        QCOMPARE(report.elementCount, qint64(5)); // Whole-input metrics never silently become road-only.
        QCOMPARE(report.dimensions[0].metrics[1].failed, qint64(0));
        data.ways[3].tags = {{"highway", "residential"}, {"noname", "yes"}};
        report = run(options); QCOMPARE(report.dimensions[0].metrics[1].failed, qint64(0));
        options = osm::qa::qualityPreset(osm::qa::QualityProfile::Buildings);
        report = run(options); QCOMPARE(report.profileElementCount, qint64(1));
        QCOMPARE(report.dimensions[0].score, 100.0); // addr:place satisfies the street|place group.
        data.nodes[10].tags.removeLast();
        report = run(options); QCOMPARE(report.dimensions[0].metrics[2].failed, qint64(1));
        options = osm::qa::qualityPreset(osm::qa::QualityProfile::Poi);
        report = run(options); QCOMPARE(report.profileElementCount, qint64(1));
        QCOMPARE(report.dimensions[0].metrics[1].failed, qint64(1));
        options.requiredTagGroups = {QStringLiteral("name|operator")};
        data.nodes[11].tags.append(osm::Tag{"operator", "学校运营方"});
        report = run(options); QCOMPARE(report.dimensions[0].metrics[1].failed, qint64(0));
        data.nodes[11].tags = {{"amenity", "no"}};
        report = run(options); QCOMPARE(report.profileElementCount, qint64(0));
        QCOMPARE(report.dimensions[0].metrics[1].checked, qint64(0));
        options.requiredTagGroups = {QStringLiteral("name||ref")}; QVERIFY(!run(options).ok());
        options = {}; options.recentDays = options.staleDays; QVERIFY(!run(options).ok());
        options = {}; options.requiredTagGroups = {QStringLiteral("name")}; QVERIFY(!run(options).ok());
    }
    void ageDistributionAndEvidence() {
        osm::OsmData data;
        const qint64 dates[]{now.addDays(-365).toMSecsSinceEpoch(), now.addDays(-1095).toMSecsSinceEpoch(),
            now.addDays(-1096).toMSecsSinceEpoch(), now.addDays(1).toMSecsSinceEpoch(), osm::kUnknownTimestamp};
        for (int i = 0; i < 5; ++i) {
            osm::Node node; node.id = i + 1; node.lat = 30; node.lon = 110 + i;
            node.timestampMs = dates[i]; data.addNode(node);
        }
        auto report = score(data); QVERIFY(report.ok());
        for (qint64 count : report.ageBuckets) QCOMPARE(count, qint64(1));
        QCOMPARE(report.timestampCount, qint64(4)); QCOMPARE(report.futureTimestampCount, qint64(1));
        QVERIFY(qAbs(report.availableWeightPercent() - 60.0) < 1e-8); QVERIFY(report.provisional());
        QVERIFY(!report.evidenceNotes.isEmpty());
        const auto root = osm::qa::qualityReportJson(report, {});
        const auto current = root.value("current").toObject();
        QVERIFY(!current.value("accuracyEvidence").toObject().value("referenceVerified").toBool(true));
        QCOMPARE(current.value("ageDistribution").toObject().value("unknown").toInteger(), qint64(1));
        QVERIFY(!root.value("baselineComparable").toBool());
        QVERIFY(osm::qa::comparableQualityReports(report, report));
        QVERIFY(!osm::qa::comparableQualityTotals(report, report));
        QVERIFY(!osm::qa::qualityReportJson(report, {}, report).value("baselineComparable").toBool());
        auto full = report; full.timestampCount = full.elementCount;
        QVERIFY(osm::qa::comparableQualityTotals(full, full));
        QVERIFY(!osm::qa::comparableQualityTotals(full, report));
        auto changed = full; changed.dimensions[0].available = !full.dimensions[0].available;
        QVERIFY(!osm::qa::comparableQualityTotals(full, changed));
        auto other = report; other.freshnessHalfLifeDays *= 2;
        QVERIFY(!osm::qa::comparableQualityReports(report, other));
        other = report; other.evaluatedAt = now.addSecs(1);
        QVERIFY(!osm::qa::comparableQualityReports(report, other));
    }
    void geometricSegments() {
        auto data = sample();
        data.nodes[2].lon = data.nodes[1].lon;
        auto result = score(data);
        QCOMPARE(result.dimensions[1].metrics[2].checked, qint64(1));
        QCOMPARE(result.dimensions[1].metrics[2].failed, qint64(1));
        QVERIFY(qAbs(result.dimensions[1].score - 200.0 / 3) < 1e-8);
        data.nodes[1].lon = -180; data.nodes[2].lon = 180;
        result = score(data); QCOMPARE(result.dimensions[1].metrics[2].failed, qint64(1));
        // Missing references must not accidentally connect across the missing node.
        data.ways[3].nodeIds = {1, 99, 2};
        result = score(data); QCOMPARE(result.dimensions[1].metrics[2].checked, qint64(0));
        data.ways[3].nodeIds = {1, 2, 1}; data.nodes[2].lon = 114.01;
        result = score(data); QCOMPARE(result.dimensions[1].metrics[2].checked, qint64(2));
        QCOMPARE(result.dimensions[1].metrics[2].failed, qint64(0));
    }
    void reportExport() {
        QTemporaryDir dir; QVERIFY(dir.isValid());
        auto data = sample(); const auto baseline = score(data);
        for (auto &node : data.nodes) node.timestampMs = osm::kUnknownTimestamp;
        data.ways[3].timestampMs = osm::kUnknownTimestamp;
        const auto current = score(data);
        const auto root = osm::qa::qualityReportJson(current, QStringLiteral("<script>&测试.osm"), baseline);
        QCOMPARE(root.value("schemaVersion").toInt(), 2);
        QCOMPARE(root.value("baseline").toObject().value("total").toDouble(), baseline.total);
        const auto dims = root.value("current").toObject().value("dimensions").toArray();
        QVERIFY(dims[3].toObject().value("score").isNull());
        QVERIFY(root.value("current").toObject().value("provisional").toBool());
        const auto html = osm::qa::qualityReportHtml(current, QStringLiteral("<script>&测试.osm"), baseline);
        QVERIFY(html.contains(QStringLiteral("&lt;script&gt;&amp;测试.osm")));
        QVERIFY(!html.contains(QStringLiteral("<script>"))); QVERIFY(html.contains(QStringLiteral("N/A")));
        QString error;
        const auto jsonPath = dir.filePath(QStringLiteral("report.json"));
        QVERIFY(osm::qa::saveQualityReport(jsonPath, current, QStringLiteral("sample.osm"), baseline, &error));
        QVERIFY(error.isEmpty()); QFile saved(jsonPath); QVERIFY(saved.open(QIODevice::ReadOnly));
        QCOMPARE(QJsonDocument::fromJson(saved.readAll()).object().value("rulesVersion").toString(), QStringLiteral("osm-quality-4"));
        saved.close();
        QVERIFY(osm::qa::saveQualityReport(dir.filePath("report.html"), current, {}, baseline, &error));
        QVERIFY(!osm::qa::saveQualityReport(jsonPath, current, jsonPath, {}, &error));
        QVERIFY(!error.isEmpty());
        QVERIFY(!osm::qa::saveQualityReport(jsonPath, {}, {}, {}, &error));
        QVERIFY(!osm::qa::saveQualityReport(dir.filePath("bad.csv"), current, {}, {}, &error));
        QVERIFY(!osm::qa::saveQualityReport(dir.filePath("missing/report.json"), current, {}, {}, &error));
        QVERIFY(saved.open(QIODevice::ReadOnly));
        QVERIFY(QJsonDocument::fromJson(saved.readAll()).isObject()); // Failed writes preserve the previous report.
    }
    void perfectAndHalfLife() {
        auto data = sample(); const auto perfect = score(data);
        QVERIFY(perfect.ok()); QCOMPARE(perfect.total, 100.0); QVERIFY(!perfect.provisional());
        data.nodes[1].timestampMs = now.addDays(-365).toMSecsSinceEpoch();
        const auto aged = score(data);
        QVERIFY(qAbs(aged.dimensions[3].score - 250.0 / 3) < 1e-8);
        QVERIFY(qAbs(aged.total - 97.5) < 1e-8);
        // Legitimate dead ends are review candidates, not confirmed defects.
        QCOMPARE(aged.dimensions[2].score, 100.0);
    }
    void missingAndFutureTimes() {
        auto data = sample();
        for (auto &node : data.nodes) node.timestampMs = osm::kUnknownTimestamp;
        data.ways[3].timestampMs = osm::kUnknownTimestamp;
        auto result = score(data);
        QVERIFY(result.ok()); QCOMPARE(result.availableDimensions, 3);
        QVERIFY(!result.dimensions[3].available); QVERIFY(result.provisional()); QCOMPARE(result.total, 100.0);
        data.nodes[1].timestampMs = now.addSecs(1).toMSecsSinceEpoch();
        result = score(data);
        QCOMPARE(result.timestampCount, qint64(1)); QCOMPARE(result.futureTimestampCount, qint64(1));
        QCOMPARE(result.dimensions[3].score, 0.0); QVERIFY(result.provisional());
        // Old/overflow-scale dates must remain finite, without integer subtraction overflow.
        data.nodes[1].timestampMs = std::numeric_limits<qint64>::min() + 1;
        result = score(data); QVERIFY(std::isfinite(result.total)); QCOMPARE(result.dimensions[3].score, 0.0);
    }
    void defectsAndTruncatedDetails() {
        auto data = sample();
        data.nodes[1].lat = 100;
        data.ways[3].nodeIds = {1, 99}; data.ways[3].tags.removeLast();
        auto result = score(data);
        QCOMPARE(result.dimensions[0].score, 25.0); // refs 1/2 and names 0/1, equal subweights
        QCOMPARE(result.dimensions[1].score, 75.0); // valid coordinates 1/2; nondegenerate way 1/1
        auto full = score(data, 1000);
        QCOMPARE(result.total, full.total);
        data.nodes[2].tags = {{QStringLiteral("name"), QStringLiteral("A")}, {QStringLiteral("name"), QStringLiteral("B")}};
        result = score(data);
        QCOMPARE(result.dimensions[2].metrics[0].failed, qint64(1));
        data.ways[3].nodeIds = {1, 1}; result = score(data);
        QCOMPARE(result.dimensions[1].metrics[1].failed, qint64(1));
    }
    void relationReferencesAndNotApplicable() {
        osm::OsmData data; osm::Relation r; r.id = 5;
        r.members = {{osm::RelationMember::Type::Relation, 5, {}}, {osm::RelationMember::Type::Way, 8, {}}};
        data.addRelation(r); const auto result = score(data);
        QVERIFY(result.ok()); QCOMPARE(result.dimensions[0].score, 50.0);
        QVERIFY(!result.dimensions[1].available); QVERIFY(!result.dimensions[3].available);
        QCOMPARE(result.availableDimensions, 1); QCOMPARE(result.total, 50.0);
    }
    void invalidInputsAndCancellation() {
        osm::OsmData empty; QVERIFY(!score(empty).ok());
        auto data = sample(); const auto topology = osm::qa::checkTopology(data);
        const auto attributes = osm::qa::checkAttributes(data);
        osm::qa::QualityOptions largeWeights; largeWeights.weights = {{1e306, 1e306, 1e306, 1e306}};
        const auto weighted = osm::qa::scoreQuality(data, topology, attributes, largeWeights);
        QVERIFY(weighted.ok()); QVERIFY(std::isfinite(weighted.total)); QVERIFY(weighted.total <= 100);
        osm::qa::QualityOptions options; options.evaluatedAt = now; options.weights[0] = 0;
        QVERIFY(!osm::qa::scoreQuality(data, topology, attributes, options).ok());
        options = {}; options.freshnessHalfLifeDays = 0;
        QVERIFY(!osm::qa::scoreQuality(data, topology, attributes, options).ok());
        std::atomic_bool cancelled{true};
        QVERIFY(!osm::qa::scoreQuality(data, topology, attributes, {}, &cancelled).ok());
        data.nodes.remove(2); QVERIFY(!osm::qa::scoreQuality(data, topology, attributes).ok());
        data.summaryOnly = true; QVERIFY(!score(data).ok());
    }
    void cleaningImprovesAndPreservesDates() {
        auto data = sample(); osm::Node duplicate = data.nodes[1]; duplicate.id = 4; data.addNode(duplicate);
        const auto before = score(data); const auto topology = osm::qa::checkTopology(data);
        const auto cleaned = osm::cleaner::cleanTopology(data, topology);
        QVERIFY(cleaned.data); const auto after = score(*cleaned.data);
        QVERIFY(after.ok()); QVERIFY(after.dimensions[2].score > before.dimensions[2].score);
        QCOMPARE(cleaned.data->nodes[1].timestampMs, data.nodes[1].timestampMs);
    }
    void metadataXmlAndBinaryCompatibility() {
        QByteArray xml = R"(<osm><node id="1" lat="30" lon="114" timestamp="2025-10-31T00:00:00Z"/>
            <node id="2" lat="30" lon="115" timestamp="invalid"/>
            <way id="3" timestamp="2026-10-31T08:00:00+08:00"><nd ref="1"/><nd ref="2"/></way>
            <relation id="4" timestamp="2026-10-30T00:00:00.123Z"/></osm>)";
        QBuffer input(&xml); input.open(QIODevice::ReadOnly); osm::OsmData data; QString error;
        QVERIFY2(osm::XmlOsmParser().parse(input, data, &error), qPrintable(error));
        QCOMPARE(data.nodes[1].timestampMs, now.addDays(-365).toMSecsSinceEpoch());
        QCOMPARE(data.nodes[2].timestampMs, osm::kUnknownTimestamp);
        QCOMPARE(data.ways[3].timestampMs, now.toMSecsSinceEpoch());
        QByteArray binary; QBuffer buffer(&binary); buffer.open(QIODevice::ReadWrite);
        QVERIFY(osm::io::OsmBinaryWriter().write(buffer, data, &error)); buffer.seek(0);
        osm::OsmData restored; QVERIFY(osm::io::OsmBinaryReader().read(buffer, restored, &error));
        QCOMPARE(restored.nodes[1].timestampMs, data.nodes[1].timestampMs);
        QCOMPARE(restored.ways[3].timestampMs, data.ways[3].timestampMs);
        QCOMPARE(restored.relations[4].timestampMs, data.relations[4].timestampMs);
        QByteArray json; QBuffer jsonBuffer(&json); jsonBuffer.open(QIODevice::WriteOnly);
        QVERIFY(osm::io::OsmJsonExporter().write(jsonBuffer, data, &error));
        const auto jsonWays = QJsonDocument::fromJson(json).object().value(QStringLiteral("ways")).toArray();
        QCOMPARE(jsonWays[0].toObject().value(QStringLiteral("timestamp")).toString(), QStringLiteral("2026-10-31T00:00:00.000Z"));
        // A real version-1 stream, not a version-2 file with its version byte changed.
        QByteArray legacy("OSMX", 4); QBuffer old(&legacy); old.open(QIODevice::ReadWrite); old.seek(4);
        QDataStream stream(&old); stream.setVersion(QDataStream::Qt_6_5); stream.setByteOrder(QDataStream::LittleEndian);
        stream << quint32(1) << QStringLiteral("legacy.osm") << false << quint64(1);
        stream << qint64(1) << double(30) << double(114) << QVector<osm::Tag>{};
        stream << quint64(0) << quint64(0); old.seek(0);
        QVERIFY2(osm::io::OsmBinaryReader().read(old, restored, &error), qPrintable(error));
        QCOMPARE(restored.nodes[1].timestampMs, osm::kUnknownTimestamp);
    }
};
QTEST_GUILESS_MAIN(TstQualityScore)
#include "tst_qualityscore.moc"
