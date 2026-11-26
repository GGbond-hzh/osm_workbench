#include "algo/qa/qualityevidence.h"
#include "algo/qa/qualityscore.h"
#include "algo/qa/qualityreport.h"
#include "io/parser/osmparser.h"
#include "io/format/osmbinarywriter.h"
#include "io/format/osmbinaryreader.h"
#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QProcess>
#include <QTemporaryDir>
#include <QtTest>
#include <cmath>

namespace {
bool write(const QString &path, const QByteArray &bytes) {
    QFile f(path); return f.open(QIODevice::WriteOnly) && f.write(bytes)==bytes.size();
}
struct Fixture {
    QTemporaryDir dir;
    osm::OsmData data;
    QJsonObject config;
    QString error;
    Fixture() {
        const QDir source(QStringLiteral(EVIDENCE_SAMPLE_PATH));
        for (const auto &name : source.entryList(QDir::Files))
            if (!QFile::copy(source.filePath(name),dir.filePath(name))) qFatal("Cannot copy evidence fixture");
        QFile manifest(dir.filePath("manifest.json"));
        if (!manifest.open(QIODevice::ReadOnly)) qFatal("Cannot open evidence manifest");
        config=QJsonDocument::fromJson(manifest.readAll()).object();
        QFile input(dir.filePath("input.osm"));
        if (!input.open(QIODevice::ReadOnly)) qFatal("Cannot open evidence input");
        if (!osm::OsmParser::createForPath(input.fileName())->parse(input,data,&error)) qFatal("Cannot parse fixture");
    }
    QString save() {
        const auto path=dir.filePath("manifest.json");
        if (!write(path,QJsonDocument(config).toJson())) qFatal("Cannot write evidence fixture");
        return path;
    }
    QJsonObject evaluate() { return osm::qa::evaluateQualityEvidence(data,save(),nullptr,&error); }
    void roadsOnly() { config.remove("extraction"); }
    void set(const char *section,const char *key,const QJsonValue &value) {
        auto o=config.value(section).toObject(); o.insert(key,value); config.insert(section,o);
    }
};
}
class TestQualityEvidence : public QObject {
    Q_OBJECT
private slots:
    void unknownObservationDateIsExplicitAndNeverInvented() {
        Fixture f; f.roadsOnly();
        f.set("roadReference","observedAt",QJsonValue());
        QVERIFY(f.evaluate().isEmpty());
        f.set("roadReference","observationDateStatus","unknown");
        const auto evidence=f.evaluate(); QVERIFY2(f.error.isEmpty(),qPrintable(f.error));
        const auto roads=evidence.value("roadComparison").toObject();
        QCOMPARE(roads.value("status").toString(),QStringLiteral("evaluated"));
        QVERIFY(roads.value("observedAt").isNull());
        QCOMPARE(roads.value("observationDateStatus").toString(),QStringLiteral("unknown"));
        QVERIFY(osm::qa::qualityEvidenceSummary(evidence).contains(QStringLiteral("未知（未核验）")));
        f.set("roadReference","observedAt","2019-12-13T00:00:00Z");
        QVERIFY(f.evaluate().isEmpty()); // Conflicting date/status cannot be silently accepted.
        f.set("roadReference","observationDateStatus","known");
        QVERIFY(!f.evaluate().isEmpty());
        f.set("roadReference","observationDateStatus","estimated");
        QVERIFY(f.evaluate().isEmpty());
    }
    void roadMatching_data() {
        QTest::addColumn<QString>("kind"); QTest::addColumn<double>("coverage");
        QTest::newRow("identical") << "identical" << 100.;
        QTest::newRow("reversed") << "reversed" << 100.;
        QTest::newRow("five-meter-offset") << "offset" << 100.;
        QTest::newRow("beyond-tolerance") << "far" << 0.;
        QTest::newRow("perpendicular-crossing") << "cross" << 0.;
        QTest::newRow("half-length-plus-endpoint-tolerance") << "half" << 60.4;
        QTest::newRow("gap-must-not-connect") << "gap" << 0.;
        QTest::newRow("no-osm-roads") << "empty" << 0.;
    }
    void roadMatching() {
        QFETCH(QString,kind); QFETCH(double,coverage);
        Fixture f; f.roadsOnly();
        if (kind=="reversed") f.data.ways[10].nodeIds={2,1};
        if (kind=="offset" || kind=="far") {
            const double meters=kind=="offset"?5:50;
            for (auto &n:f.data.nodes) n.lat+=meters/6371008.8*180/3.14159265358979323846;
        }
        if (kind=="cross") {
            f.data.nodes[1].lon=f.data.nodes[2].lon=114.001;
            f.data.nodes[1].lat=29.9995; f.data.nodes[2].lat=30.0005;
        }
        if (kind=="half") f.data.nodes[2].lon=114.001;
        if (kind=="gap") f.data.ways[10].nodeIds={1,999,2};
        if (kind=="empty") f.data.ways.clear();
        const auto result=f.evaluate(); QVERIFY2(f.error.isEmpty(),qPrintable(f.error));
        const auto r=result.value("roadComparison").toObject();
        QCOMPARE(r.value("status").toString(),QStringLiteral("evaluated"));
        QVERIFY(std::abs(r.value("referenceCoveragePercent").toDouble()-coverage)<3.0);
        if (kind=="offset") QVERIFY(std::abs(r.value("matchedOsmMeanDistanceMeters").toDouble()-5)<.02);
        if (kind=="far" || kind=="cross" || kind=="gap" || kind=="empty")
            QVERIFY(r.value("matchedOsmMeanDistanceMeters").isNull());
        if (kind=="gap" || kind=="empty") QVERIFY(r.value("osmAgreementPercent").isNull());
        QVERIFY(!r.value("independenceAudited").toBool()); QVERIFY(!result.value("affectsRuleTotal").toBool());
    }
    void noReferenceInCoverageIsNotAssessed() {
        Fixture f; f.roadsOnly(); f.set("roadReference","coverage",QJsonArray{115.,31.,115.01,31.01});
        const auto r=f.evaluate().value("roadComparison").toObject(); QVERIFY2(f.error.isEmpty(),qPrintable(f.error));
        QCOMPARE(r.value("status").toString(),QStringLiteral("not-assessed"));
        QVERIFY(r.value("referenceCoveragePercent").isNull());
    }
    void invalidManifests_data() {
        QTest::addColumn<QString>("key"); QTest::addColumn<QJsonValue>("value");
        QTest::newRow("source") << "source" << QJsonValue("");
        QTest::newRow("crs") << "crs" << QJsonValue("EPSG:3857");
        QTest::newRow("date-without-zone") << "observedAt" << QJsonValue("2026-10-31T00:00:00");
        QTest::newRow("missing-file") << "path" << QJsonValue("missing.geojson");
        QTest::newRow("tolerance") << "toleranceMeters" << QJsonValue(0);
        QTest::newRow("step") << "sampleStepMeters" << QJsonValue(11);
        QTest::newRow("independence") << "independent" << QJsonValue("yes");
        QTest::newRow("large-region") << "coverage" << QJsonValue(QJsonArray{110,20,120,30});
        QTest::newRow("score-not-boolean") << "scoreAccuracy" << QJsonValue("true");
        QTest::newRow("filter-not-array") << "osmHighways" << QJsonValue("residential");
        QTest::newRow("empty-filter") << "osmHighways" << QJsonValue(QJsonArray{});
        QTest::newRow("duplicate-filter") << "osmHighways" << QJsonValue(QJsonArray{"residential","residential"});
        QTest::newRow("invalid-filter") << "osmHighways" << QJsonValue(QJsonArray{"no"});
    }
    void invalidManifests() {
        QFETCH(QString,key); QFETCH(QJsonValue,value);
        Fixture f; f.roadsOnly(); f.set("roadReference",key.toUtf8().constData(),value);
        QVERIFY(f.evaluate().isEmpty()); QVERIFY(!f.error.isEmpty());
    }
    void invalidGeometryAndCancellation() {
        Fixture f; f.roadsOnly();
        QVERIFY(write(f.dir.filePath("roads.geojson"),R"({"type":"FeatureCollection","features":[{"type":"Feature","geometry":{"type":"LineString","coordinates":[[200,30],[114,30]]}}]})"));
        QVERIFY(f.evaluate().isEmpty()); QVERIFY(!f.error.isEmpty());
        std::atomic_bool cancel{true};
        QVERIFY(osm::qa::evaluateQualityEvidence(f.data,f.save(),&cancel,&f.error).isEmpty());
        QVERIFY(f.error.contains(QStringLiteral("取消")));
        f.config.insert("version",1.5); QVERIFY(f.evaluate().isEmpty());
    }
    void emptyReferenceDoesNotCondemnOsm() {
        Fixture f; f.roadsOnly();
        QVERIFY(write(f.dir.filePath("roads.geojson"),R"({"type":"FeatureCollection","features":[]})"));
        const auto r=f.evaluate().value("roadComparison").toObject(); QVERIFY(f.error.isEmpty());
        QVERIFY(r.value("referenceCoveragePercent").isNull());
        QVERIFY(r.value("osmAgreementPercent").isNull());
        QCOMPARE(r.value("status").toString(),QStringLiteral("not-assessed"));
    }
    void samplingLimitIsReported() {
        Fixture f; f.roadsOnly();
        f.set("roadReference","coverage",QJsonArray{113.5,29.5,114.5,30.5});
        f.set("roadReference","sampleStepMeters",1);
        QJsonArray coordinates;
        for (int i=0;i<30;++i) coordinates.append(QJsonArray{i%2?114.49:113.51,30.});
        const QJsonObject geometry{{"type","LineString"},{"coordinates",coordinates}};
        const QJsonObject feature{{"type","Feature"},{"geometry",geometry}};
        const QJsonObject collection{{"type","FeatureCollection"},{"features",QJsonArray{feature}}};
        QVERIFY(write(f.dir.filePath("roads.geojson"),QJsonDocument(collection).toJson()));
        QVERIFY(f.evaluate().isEmpty()); QVERIFY2(f.error.contains("200"),qPrintable(f.error));
    }
    void extractionEvidence_data() {
        QTest::addColumn<QString>("strategy"); QTest::addColumn<bool>("sameTime"); QTest::addColumn<int>("expected");
        QTest::newRow("simple-same-snapshot") << "simple" << true << 2;
        QTest::newRow("unknown-strategy") << "unknown" << true << 0;
        QTest::newRow("complete-ways") << "complete_ways" << true << 0;
        QTest::newRow("different-snapshot") << "simple" << false << 0;
    }
    void extractionEvidence() {
#ifndef OSM_WB_HAVE_GEOS
        QSKIP("Extraction spatial attribution requires GEOS");
#endif
        QFETCH(QString,strategy); QFETCH(bool,sameTime); QFETCH(int,expected);
        Fixture f; f.config.remove("roadReference"); f.set("extraction","strategy",strategy);
        if (!sameTime) f.set("extraction","upstreamSnapshotUtc","2026-10-30T00:00:00Z");
        const auto r=f.evaluate().value("extraction").toObject(); QVERIFY2(f.error.isEmpty(),qPrintable(f.error));
        QCOMPARE(r.value("missingReferenceOccurrences").toInt(),5);
        QCOMPARE(r.value("outsideBoundaryOccurrences").toInt(),2); // Node 4 on boundary is inside.
        QCOMPARE(r.value("explainableByDeclaredSimpleExtraction").toInt(),expected);
        QCOMPARE(r.value("unresolvedOccurrences").toInt(),5-expected);
        QCOMPARE(r.value("uniqueTargetsFoundUpstream").toInt(),4);
        QVERIFY(!r.value("snapshotIndependentlyVerified").toBool());
    }
    void holesAndInvalidBoundary() {
#ifndef OSM_WB_HAVE_GEOS
        QSKIP("Extraction spatial attribution requires GEOS");
#endif
        Fixture f; f.config.remove("roadReference");
        QFile parent(f.dir.filePath("upstream.osm")); QVERIFY(parent.open(QIODevice::ReadOnly));
        auto xml=parent.readAll(); parent.close(); xml.replace("lon=\"114.003\"","lon=\"114.001\"");
        QVERIFY(write(parent.fileName(),xml));
        QVERIFY(write(f.dir.filePath("boundary.geojson"),R"({"type":"Polygon","coordinates":[[[113.999,29.999],[114.003,29.999],[114.003,30.001],[113.999,30.001],[113.999,29.999]],[[114.0005,29.9995],[114.0005,30.0005],[114.0015,30.0005],[114.0015,29.9995],[114.0005,29.9995]]]})"));
        auto r=f.evaluate().value("extraction").toObject(); QVERIFY2(f.error.isEmpty(),qPrintable(f.error));
        QCOMPARE(r.value("explainableByDeclaredSimpleExtraction").toInt(),3);
        QVERIFY(write(f.dir.filePath("boundary.geojson"),R"({"type":"Polygon","coordinates":[[[114,30],[115,31],[115,30],[114,31],[114,30]]]})"));
        QVERIFY(f.evaluate().isEmpty()); QVERIFY(!f.error.isEmpty());
    }
    void selectiveXmlAndBinaryRetention() {
        Fixture f; osm::OsmData parent; QString error;
        QFile xml(f.dir.filePath("upstream.osm")); QVERIFY(xml.open(QIODevice::ReadOnly));
        QVERIFY(osm::OsmParser::createForPath(xml.fileName())->parse(xml,parent,&error));
        const auto binary=f.dir.filePath("upstream.osmx"); QFile out(binary); QVERIFY(out.open(QIODevice::WriteOnly));
        QVERIFY(osm::io::OsmBinaryWriter().write(out,parent,&error)); out.close();
        for (const auto &path : {xml.fileName(),binary}) {
            osm::OsmData selected;
            selected.retainElement=[](osm::RelationMember::Type type,qint64 id) {
                return type==osm::RelationMember::Type::Node && id==3;
            };
            QFile in(path); QVERIFY(in.open(QIODevice::ReadOnly));
            const bool ok=path.endsWith("osmx")?osm::io::OsmBinaryReader().read(in,selected,&error)
                :osm::OsmParser::createForPath(path)->parse(in,selected,&error);
            QVERIFY2(ok,qPrintable(error)); QCOMPARE(selected.nodes.size(),1);
            QVERIFY(selected.nodes.contains(3)); QVERIFY(selected.ways.isEmpty()); QVERIFY(selected.relations.isEmpty());
        }
#ifdef OSM_WB_HAVE_GEOS
        f.config.remove("roadReference"); f.set("extraction","upstreamPath","upstream.osmx");
        QCOMPARE(f.evaluate().value("extraction").toObject().value("explainableByDeclaredSimpleExtraction").toInt(),2);
        QVERIFY2(f.error.isEmpty(),qPrintable(f.error));
#endif
    }
    void scoreExportAndFingerprint() {
        Fixture f; f.roadsOnly(); osm::qa::QualityOptions options;
        const auto topology=osm::qa::checkTopology(f.data); const auto attributes=osm::qa::checkAttributes(f.data);
        const auto plain=osm::qa::scoreQuality(f.data,topology,attributes,options); QVERIFY(plain.ok());
        options.evidenceFile=f.save();
        const auto report=osm::qa::scoreQuality(f.data,topology,attributes,options); QVERIFY2(report.ok(),qPrintable(report.error));
        QCOMPARE(report.total,plain.total); QVERIFY(!report.externalEvidence.isEmpty());
        QString saveError;
        QVERIFY(!osm::qa::saveQualityReport(options.evidenceFile,report,"input.osm",{},&saveError));
        QVERIFY(saveError.contains(QStringLiteral("证据")));
        const auto json=osm::qa::qualityReportJson(report,"input.osm");
        QCOMPARE(json.value("current").toObject().value("externalEvidence").toObject(),report.externalEvidence);
        f.set("roadReference","source","<script>changed</script>"); f.save();
        const auto changed=osm::qa::scoreQuality(f.data,topology,attributes,options); QVERIFY(changed.ok());
        QVERIFY(!osm::qa::comparableQualityReports(report,changed));
        const auto html=osm::qa::qualityReportHtml(changed,"input.osm");
        QVERIFY(html.contains("&lt;script&gt;changed&lt;/script&gt;")); QVERIFY(!html.contains("<script>"));
        f.set("roadReference","path","not-found"); f.save();
        QVERIFY(!osm::qa::scoreQuality(f.data,topology,attributes,options).ok());
    }
    void referenceAccuracyChangesTotalAndRetainsRules() {
        Fixture f; f.roadsOnly(); f.data.ways.remove(11);
        // Equal-length parallel ways: one matches, the other is 56 m away.
        auto a=f.data.nodes[1], b=f.data.nodes[2]; a.id=3; b.id=4;
        a.lat+=.0005; b.lat+=.0005;
        f.data.nodes.insert(3,a); f.data.nodes.insert(4,b);
        auto second=f.data.ways[10]; second.id=20; second.nodeIds={3,4};
        f.data.ways.insert(20,second);
        const auto topology=osm::qa::checkTopology(f.data);
        const auto attributes=osm::qa::checkAttributes(f.data);
        osm::qa::QualityOptions options; options.evidenceFile=f.save();
        const auto plain=osm::qa::scoreQuality(f.data,topology,attributes,options);
        f.set("roadReference","scoreAccuracy",true); f.save();
        const auto report=osm::qa::scoreQuality(f.data,topology,attributes,options);
        QVERIFY2(report.ok(),qPrintable(report.error)); QVERIFY(report.referenceAccuracy);
        QVERIFY(report.provisional()); QVERIFY(report.dimensions[1].metrics.isEmpty());
        QVERIFY(std::abs(report.dimensions[1].score-50)<1e-6);
        QCOMPARE(report.intrinsicAccuracy.score,plain.dimensions[1].score);
        QCOMPARE(report.intrinsicAccuracy.metrics.size(),3);
        double used=0,expected=0;
        for(int i=0;i<4;++i) if(report.dimensions[i].available) {
            used+=options.weights[i]; expected+=report.dimensions[i].score*options.weights[i];
        }
        QVERIFY(std::abs(report.total-expected/used)<1e-9);
        QVERIFY(report.total<plain.total);
        QVERIFY(!osm::qa::comparableQualityReports(plain,report));
        const auto root=osm::qa::qualityReportJson(report,"input.osm");
        QCOMPARE(root.value("rulesVersion").toString(),QStringLiteral("osm-quality-5-reference"));
        const auto evidence=root.value("current").toObject().value("accuracyEvidence").toObject();
        QCOMPARE(evidence.value("kind").toString(),QStringLiteral("reference-road-conformance"));
        QVERIFY(!evidence.value("absoluteTruthVerified").toBool());
        QCOMPARE(evidence.value("intrinsicRuleChecks").toObject().value("metrics").toArray().size(),3);
        QVERIFY(report.externalEvidence.value("affectsRuleTotal").toBool());
        QVERIFY(osm::qa::qualityReportHtml(report,"input.osm").contains(QStringLiteral("保留的坐标与路径规则诊断")));
        // Filters change the denominator. An excluded class is never a failed match.
        f.data.ways[20].tags={{"highway","footway"}};
        f.set("roadReference","osmHighways",QJsonArray{"residential"}); f.save();
        const auto filtered=osm::qa::scoreQuality(f.data,osm::qa::checkTopology(f.data),osm::qa::checkAttributes(f.data),options);
        QVERIFY2(filtered.ok(),qPrintable(filtered.error));
        QCOMPARE(filtered.dimensions[1].score,100.);
    }
    void referenceScoringUnavailableNeverFallsBackToRules_data() {
        QTest::addColumn<bool>("emptyReference");
        QTest::newRow("no-reference")<<true;
        QTest::newRow("no-selected-osm")<<false;
    }
    void referenceScoringUnavailableNeverFallsBackToRules() {
        QFETCH(bool,emptyReference);
        Fixture f; f.roadsOnly(); f.set("roadReference","scoreAccuracy",true);
        if(emptyReference) QVERIFY(write(f.dir.filePath("roads.geojson"),R"({"type":"FeatureCollection","features":[]})"));
        else f.set("roadReference","osmHighways",QJsonArray{"motorway"});
        osm::qa::QualityOptions options; options.evidenceFile=f.save();
        const auto report=osm::qa::scoreQuality(f.data,osm::qa::checkTopology(f.data),osm::qa::checkAttributes(f.data),options);
        QVERIFY2(report.ok(),qPrintable(report.error)); QVERIFY(report.referenceAccuracy);
        QVERIFY(!report.dimensions[1].available); QCOMPARE(report.availableDimensions,3);
        QVERIFY(report.intrinsicAccuracy.available); QCOMPARE(report.intrinsicAccuracy.score,100.);
        const auto current=osm::qa::qualityReportJson(report,"input.osm").value("current").toObject();
        QVERIFY(current.value("dimensions").toArray()[1].toObject().value("score").isNull());
    }
    void regionalReferenceAggregationAndHalos() {
        Fixture f; f.roadsOnly(); f.data.ways.remove(11);
        auto common=f.config.value("roadReference").toObject(); common.remove("path"); common.remove("coverage");
        common.insert("scoreAccuracy",true);
        // Split at latitude 30: the reference lies on the shared edge, while
        // the parallel OSM way is in the southern cell, within matching distance.
        QJsonArray cells{
            QJsonObject{{"id","south"},{"path","roads.geojson"},{"coverage",QJsonArray{113.999,29.999,114.003,30.}}},
            QJsonObject{{"id","north"},{"path","roads.geojson"},{"coverage",QJsonArray{113.999,30.,114.003,30.001}}}};
        common.insert("regions",cells); f.config.insert("roadReference",common);
        for(auto &node:f.data.nodes) node.lat-=.00005;
        const auto evidence=f.evaluate(); QVERIFY2(f.error.isEmpty(),qPrintable(f.error));
        const auto road=evidence.value("roadComparison").toObject();
        QCOMPARE(road.value("regionCount").toInt(),2);
        QCOMPARE(road.value("osmAgreementPercent").toDouble(),100.);
        QCOMPARE(road.value("referenceCoveragePercent").toDouble(),100.);
        QVERIFY(road.value("matchedReferenceLengthMeters").toDouble()>190);
        QVERIFY(road.value("matchedReferenceLengthMeters").toDouble()<200); // no double boundary counting
        QCOMPARE(road.value("regions").toArray()[0].toObject().value("referenceLengthMeters").toDouble(),0.);
        osm::qa::QualityOptions options; options.evidenceFile=f.save();
        const auto report=osm::qa::scoreQuality(f.data,osm::qa::checkTopology(f.data),osm::qa::checkAttributes(f.data),options);
        QVERIFY(report.ok()); QCOMPARE(report.dimensions[1].score,100.);
        // Each reference region is protected against destructive report export.
        QString error;
        QVERIFY(!osm::qa::saveQualityReport(f.dir.filePath("roads.geojson"),report,"input.osm",{},&error));
        QVERIFY(error.contains(QStringLiteral("证据")));
        const auto selected = osm::qa::evaluateQualityEvidence(f.data, options.evidenceFile, nullptr, &error,
                                                               QStringLiteral("north"), 2);
        QVERIFY2(error.isEmpty(), qPrintable(error));
        const auto selectedRoad = selected.value("roadComparison").toObject();
        QCOMPARE(selectedRoad.value("regionCount").toInt(), 1);
        QCOMPARE(selectedRoad.value("toleranceMeters").toDouble(), 2.);
        QVERIFY(selected.value("fingerprint") != evidence.value("fingerprint"));
        QVERIFY(osm::qa::evaluateQualityEvidence(f.data, options.evidenceFile, nullptr, &error,
                                                QStringLiteral("missing"), 2).isEmpty());
        QVERIFY(!error.isEmpty());
        auto overlapping=cells[1].toObject(); overlapping.insert("coverage",QJsonArray{113.999,29.9995,114.003,30.001});
        cells[1]=overlapping; f.set("roadReference","regions",cells);
        QVERIFY(f.evaluate().isEmpty()); QVERIFY(f.error.contains(QStringLiteral("重叠")));
    }
    void cliEndToEnd() {
        Fixture f; f.roadsOnly(); const auto manifest=f.save();
        QString cli=QDir(QCoreApplication::applicationDirPath()).filePath("osm_cli");
#ifdef Q_OS_WIN
        cli+=".exe";
#endif
        const auto destination=f.dir.filePath("report.json");
        QProcess p; p.start(cli,{f.dir.filePath("input.osm"),"--quality-evidence",manifest,"--quality-report",destination});
        QVERIFY(p.waitForFinished(30000)); QCOMPARE(p.exitCode(),0);
        QFile report(destination); QVERIFY(report.open(QIODevice::ReadOnly)); const auto bytes=report.readAll(); report.close();
        const auto json=QJsonDocument::fromJson(bytes).object();
        QVERIFY(!json.value("current").toObject().value("externalEvidence").toObject().isEmpty());
        f.set("roadReference","path","missing.geojson"); f.save();
        p.start(cli,{f.dir.filePath("input.osm"),"--quality-evidence",manifest,"--quality-report",destination});
        QVERIFY(p.waitForFinished(30000)); QVERIFY(p.exitCode()!=0);
        QVERIFY(report.open(QIODevice::ReadOnly)); QCOMPARE(report.readAll(),bytes);
    }
};
QTEST_GUILESS_MAIN(TestQualityEvidence)
#include "tst_qualityevidence.moc"
