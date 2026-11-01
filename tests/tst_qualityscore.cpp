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
#include <QtTest>
#include <limits>
#include <cmath>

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
        QCOMPARE(root.value("schemaVersion").toInt(), 1);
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
        QCOMPARE(QJsonDocument::fromJson(saved.readAll()).object().value("rulesVersion").toString(), QStringLiteral("osm-quality-2"));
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
