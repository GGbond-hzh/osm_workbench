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
