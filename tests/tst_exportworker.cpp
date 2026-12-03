// ============================================================================
// tst_exportworker.cpp —— 导出工作流测试（Qt Test）
// 所属：tests（经 ctest 运行；直接编译 src/app/exportworker.cpp）
//
// 作用：覆盖 osm→osmx、osm→json、osmx→osmx、osmx→json 四条往返、源文件缺失报错、
//       输出目录不存在报错、取消返回"导出已取消"、JSON 导出进度必达 100。
// 思路：对真实文件做往返验证；样例输入路径由 CMake 以 SAMPLE_OSM_PATH
//       宏注入（指向 data/sample/sample.osm）。
// 调用：由 tests/CMakeLists.txt 注册为 ctest 用例。
// ============================================================================

#include "exportworker.h"

#include "io/format/osmbinaryreader.h"
#include "io/format/navdata.h"
#include "io/format/navreader.h"
#include "data/osm/osmdata.h"

#include <QJsonDocument>
#include <QJsonObject>
#include <QSqlDatabase>
#include <QSqlQuery>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QtTest>
#include <algorithm>
#include <QDateTime>

using QL1S = QLatin1String;

// 样例文件路径由 CMake 定义（tests/CMakeLists.txt）
#ifndef SAMPLE_OSM_PATH
#error "SAMPLE_OSM_PATH must be defined by CMake"
#endif

namespace {

struct ExportResult {
    bool ok = false;
    QString message;
    QString outputPath;
    double elapsedMs = 0;
};

// 同步执行导出（run() 直接调用，信号同步发出）
ExportResult runExport(const QString &source, const QString &output)
{
    ExportWorker worker;
    QSignalSpy okSpy(&worker, &ExportWorker::exportFinished);
    QSignalSpy failSpy(&worker, &ExportWorker::exportFailed);
    worker.setSourceFile(source);
    worker.setOutputFile(output);
    worker.run();
    ExportResult result;
    if (okSpy.count() == 1) {
        result.ok = true;
        result.outputPath = okSpy.at(0).at(0).toString();
        result.elapsedMs = okSpy.at(0).at(1).toDouble();
    } else if (failSpy.count() == 1) {
        result.message = failSpy.at(0).at(0).toString();
    }
    return result;
}

osm::OsmData readOsmxOrFail(const QString &path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return osm::OsmData{};
    osm::OsmData data;
    QString error;
    osm::io::OsmBinaryReader reader;
    if (!reader.read(file, data, &error))
        qWarning() << "read failed:" << error;
    return data;
}

} // namespace

class TstExportWorker : public QObject
{
    Q_OBJECT
private slots:
    void mergeReferencesAndDeduplicate();
    void mergedMetadataUsesLatestKnownSource();
    void atomicFailureAndCancel();
    void exportOsmToOsmx();
    void exportOsmToJson();
    void exportOsmToOsmnav();
    void exportOsmToSqlite();
    void exportOsmxToOsmx();
    void exportOsmxToJson();
    void missingSourceFails();
    void invalidOutputDirFails();
    void cancelFailsWithCancelMessage();
    void jsonExportReportsWriteProgress();
};

void TstExportWorker::mergedMetadataUsesLatestKnownSource()
{
    QTemporaryDir dir;
    QStringList paths;
    const QStringList dates{QStringLiteral("2025-01-01T00:00:00Z"), QStringLiteral("2026-01-01T00:00:00Z")};
    for (int i = 0; i < 2; ++i) {
        const auto path = dir.filePath(QStringLiteral("source%1.osm").arg(i));
        QFile file(path); QVERIFY(file.open(QIODevice::WriteOnly));
        file.write(QStringLiteral("<osm><node id=\"1\" lat=\"30\" lon=\"114\" timestamp=\"%1\"/></osm>").arg(dates[i]).toUtf8());
        file.close(); paths << path;
    }
    for (int order = 0; order < 2; ++order) {
        if (order) std::reverse(paths.begin(), paths.end());
        ExportWorker worker; worker.setSourceFiles(paths);
        const auto output = dir.filePath(QStringLiteral("merged%1.osmx").arg(order)); worker.setOutputFile(output);
        QSignalSpy success(&worker, &ExportWorker::exportFinished); worker.run(); QCOMPARE(success.size(), 1);
        const auto data = readOsmxOrFail(output); QCOMPARE(data.nodes.size(), 1);
        QCOMPARE(data.nodes[1].timestampMs, QDateTime::fromString(dates[1], Qt::ISODate).toMSecsSinceEpoch());
    }
}

void TstExportWorker::exportOsmToOsmx()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString outPath = dir.filePath(QStringLiteral("out.osmx"));
    const ExportResult r = runExport(QStringLiteral(SAMPLE_OSM_PATH), outPath);
    QVERIFY2(r.ok, qPrintable(r.message));

    const osm::OsmData data = readOsmxOrFail(outPath);
    QCOMPARE(data.nodes.size(), 4);
    QCOMPARE(data.ways.size(), 1);
    QCOMPARE(data.relations.size(), 1);
    QCOMPARE(data.sourceFile, QStringLiteral(SAMPLE_OSM_PATH));
}

void TstExportWorker::exportOsmToJson()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString outPath = dir.filePath(QStringLiteral("out.json"));
    const ExportResult r = runExport(QStringLiteral(SAMPLE_OSM_PATH), outPath);
    QVERIFY2(r.ok, qPrintable(r.message));

    QFile file(outPath);
    QVERIFY(file.open(QIODevice::ReadOnly));
    QJsonParseError parseError;
    const QJsonDocument doc = QJsonDocument::fromJson(file.readAll(), &parseError);
    QCOMPARE(parseError.error, QJsonParseError::NoError);
    const QJsonObject root = doc.object();
    QCOMPARE(root.value(QL1S("nodes")).toArray().size(), 4);
    QCOMPARE(root.value(QL1S("ways")).toArray().size(), 1);
    QCOMPARE(root.value(QL1S("relations")).toArray().size(), 1);
}

void TstExportWorker::exportOsmToOsmnav()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString outPath = dir.filePath(QStringLiteral("out.osmnav"));
    const ExportResult r = runExport(QStringLiteral(SAMPLE_OSM_PATH), outPath);
    QVERIFY2(r.ok, qPrintable(r.message));

    QFile file(outPath);
    QVERIFY(file.open(QIODevice::ReadOnly));
    osm::nav::NavDataset dataset;
    osm::nav::NavIndex index;
    QString error;
    QVERIFY2(osm::nav::NavReader().read(file, dataset, &index, &error), qPrintable(error));
    QCOMPARE(dataset.roads.size(), 1);
    QCOMPARE(dataset.pois.size(), 1);
    QCOMPARE(dataset.roads.first().sourceWayId, qint64(2001));
    QCOMPARE(dataset.pois.first().sourceNodeId, qint64(1004));
    QVERIFY(index.findRoad(2001));
    QVERIFY(index.findPoi(1004));
}

void TstExportWorker::exportOsmToSqlite()
{
    if (!QSqlDatabase::isDriverAvailable(QStringLiteral("QSQLITE")))
        QSKIP("QSQLITE 驱动不可用");
    QTemporaryDir dir;
    const QString outPath = dir.filePath(QStringLiteral("out.sqlite"));
    const ExportResult r = runExport(QStringLiteral(SAMPLE_OSM_PATH), outPath);
    QVERIFY2(r.ok, qPrintable(r.message));

    const QString connection = QStringLiteral("tst_exportworker_sqlite");
    {
        QSqlDatabase db = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), connection);
        db.setDatabaseName(outPath);
        QVERIFY(db.open());
        QSqlQuery query(db);
        QVERIFY(query.exec(QStringLiteral("SELECT COUNT(*) FROM nav_roads")));
        QVERIFY(query.next());
        QCOMPARE(query.value(0).toInt(), 1);
        QVERIFY(query.exec(QStringLiteral("SELECT COUNT(*) FROM nav_road_adjacency")));
        QVERIFY(query.next());
        QCOMPARE(query.value(0).toInt(), 6);
        QVERIFY(query.exec(QStringLiteral("SELECT COUNT(*) FROM nav_pois")));
        QVERIFY(query.next());
        QCOMPARE(query.value(0).toInt(), 1);
        db.close();
    }
    QSqlDatabase::removeDatabase(connection);
}

void TstExportWorker::exportOsmxToOsmx()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    // 先把样例转成 .osmx，再以 .osmx 为源导出，验证等价性
    const QString first = dir.filePath(QStringLiteral("first.osmx"));
    const ExportResult r1 = runExport(QStringLiteral(SAMPLE_OSM_PATH), first);
    QVERIFY2(r1.ok, qPrintable(r1.message));

    const QString second = dir.filePath(QStringLiteral("second.osmx"));
    const ExportResult r2 = runExport(first, second);
    QVERIFY2(r2.ok, qPrintable(r2.message));

    const osm::OsmData data = readOsmxOrFail(second);
    QCOMPARE(data.nodes.size(), 4);
    QCOMPARE(data.ways.size(), 1);
    QCOMPARE(data.relations.size(), 1);
    QCOMPARE(data.ways.value(2001).nodeIds, (QVector<qint64>{1001, 1002, 1003, 1004}));
}

void TstExportWorker::exportOsmxToJson()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    // GUI 的"导入 .osmx → 导出 JSON"路径：先转成 .osmx，再以 .osmx 为源导出
    const QString osmxPath = dir.filePath(QStringLiteral("source.osmx"));
    const ExportResult r1 = runExport(QStringLiteral(SAMPLE_OSM_PATH), osmxPath);
    QVERIFY2(r1.ok, qPrintable(r1.message));

    const QString jsonPath = dir.filePath(QStringLiteral("out.json"));
    const ExportResult r2 = runExport(osmxPath, jsonPath);
    QVERIFY2(r2.ok, qPrintable(r2.message));

    QFile file(jsonPath);
    QVERIFY(file.open(QIODevice::ReadOnly));
    QJsonParseError parseError;
    const QJsonDocument doc = QJsonDocument::fromJson(file.readAll(), &parseError);
    QCOMPARE(parseError.error, QJsonParseError::NoError);
    const QJsonObject root = doc.object();
    QCOMPARE(root.value(QL1S("nodes")).toArray().size(), 4);
    QCOMPARE(root.value(QL1S("ways")).toArray().size(), 1);
    QCOMPARE(root.value(QL1S("relations")).toArray().size(), 1);
    // source_file 记录"这一次导出的源"：.osmx 路径
    QCOMPARE(root.value(QL1S("source_file")).toString(), osmxPath);
}

void TstExportWorker::missingSourceFails()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const ExportResult r = runExport(dir.filePath(QStringLiteral("不存在.osm")),
                                     dir.filePath(QStringLiteral("out.osmx")));
    QVERIFY(!r.ok);
    QVERIFY(!r.message.isEmpty());
    QVERIFY(!QFileInfo::exists(dir.filePath(QStringLiteral("out.osmx"))));
}

void TstExportWorker::invalidOutputDirFails()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const ExportResult r = runExport(QStringLiteral(SAMPLE_OSM_PATH),
                                     dir.filePath(QStringLiteral("不存在目录/out.osmx")));
    QVERIFY(!r.ok);
    QVERIFY(!r.message.isEmpty());
}

void TstExportWorker::cancelFailsWithCancelMessage()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    ExportWorker worker;
    QSignalSpy failSpy(&worker, &ExportWorker::exportFailed);
    worker.setSourceFile(QStringLiteral(SAMPLE_OSM_PATH));
    worker.setOutputFile(dir.filePath(QStringLiteral("out.osmx")));
    worker.cancel();
    worker.run();
    QCOMPARE(failSpy.count(), 1);
    QCOMPARE(failSpy.at(0).at(0).toString(), QStringLiteral("导出已取消"));
}

void TstExportWorker::jsonExportReportsWriteProgress()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    ExportWorker worker;
    QSignalSpy progressSpy(&worker, &ExportWorker::progressChanged);
    QSignalSpy okSpy(&worker, &ExportWorker::exportFinished);
    worker.setSourceFile(QStringLiteral(SAMPLE_OSM_PATH));
    worker.setOutputFile(dir.filePath(QStringLiteral("out.json")));
    worker.run();
    QCOMPARE(okSpy.count(), 1);
    // 解析与写入阶段均上报进度，最终到 100
    QVERIFY(progressSpy.count() > 0);
    const int last = progressSpy.at(progressSpy.count() - 1).at(0).toInt();
    QCOMPARE(last, 100);
}


void TstExportWorker::mergeReferencesAndDeduplicate()
{
    QTemporaryDir dir;
    auto fixture = [&](QString name, int lon) {
        auto path = dir.filePath(name);
        QFile file(path);
        if (!file.open(QIODevice::WriteOnly)) return QString{};
        file.write(QStringLiteral(
            "<osm version=\"0.6\"><node id=\"1\" lat=\"30\" lon=\"%1\"/>"
            "<node id=\"2\" lat=\"31\" lon=\"110\"/>"
            "<way id=\"10\"><nd ref=\"1\"/><nd ref=\"2\"/><nd ref=\"-1\"/></way>"
            "<relation id=\"20\"><member type=\"way\" ref=\"10\" role=\"outer\"/>"
            "<member type=\"relation\" ref=\"21\" role=\"child\"/></relation>"
            "<relation id=\"21\"><member type=\"relation\" ref=\"20\" role=\"parent\"/>"
            "<member type=\"node\" ref=\"1\" role=\"label\"/></relation></osm>").arg(lon).toUtf8());
        return path;
    };
    const auto a = fixture("a.osm", 110);
    const auto b = fixture("b.osm", 114);
    const auto intermediate = dir.filePath("b.osmx");
    QVERIFY(runExport(b, intermediate).ok);
    ExportWorker worker;
    QSignalSpy ok(&worker, &ExportWorker::exportFinished);
    QSignalSpy failed(&worker, &ExportWorker::exportFailed);
    QSignalSpy progress(&worker, &ExportWorker::progressChanged);
    const auto output = dir.filePath("merged.osmx");
    worker.setSourceFiles({a, intermediate, a}); // mixed input + identical file dedup
    worker.setOutputFile(output);
    worker.run();
    QVERIFY2(ok.size() == 1, failed.isEmpty() ? "no result" : qPrintable(failed[0][0].toString()));
    const auto data = readOsmxOrFail(output);
    QCOMPARE(data.nodes.size(), 3);
    QCOMPARE(data.ways.size(), 2);
    QCOMPARE(data.relations.size(), 4);
    QCOMPARE(data.bounds.minLon, 110.0);
    QCOMPARE(data.bounds.maxLon, 114.0);
    QVERIFY(!data.nodes.contains(-1)); // must remain a dangling reference
    for (const auto &way : data.ways) {
        QVERIFY(data.nodes.contains(way.nodeIds[0]));
        QCOMPARE(way.nodeIds[1], qint64(2));
        QCOMPARE(way.nodeIds[2], qint64(-1));
    }
    for (const auto &relation : data.relations) {
        if (relation.members[0].type == osm::RelationMember::Type::Way) {
            const auto &way = data.ways[relation.members[0].ref];
            QVERIFY(way.id != 0);
            const auto &child = data.relations[relation.members[1].ref];
            QCOMPARE(child.members[0].ref, relation.id);
            QCOMPARE(child.members[1].ref, way.nodeIds[0]);
        }
    }
    int previous = -1;
    for (const auto &args : progress) { QVERIFY(args[0].toInt() >= previous); previous = args[0].toInt(); }
    QCOMPARE(previous, 100);
    const auto json = dir.filePath("merged.json");
    ExportWorker jsonWorker;
    QSignalSpy jsonOk(&jsonWorker, &ExportWorker::exportFinished);
    jsonWorker.setSourceFiles({a, intermediate}); jsonWorker.setOutputFile(json); jsonWorker.run();
    QCOMPARE(jsonOk.size(), 1);
    QFile jsonFile(json); QVERIFY(jsonFile.open(QIODevice::ReadOnly));
    const auto root = QJsonDocument::fromJson(jsonFile.readAll()).object();
    QCOMPARE(root["nodes"].toArray().size(), 3);
    QCOMPARE(root["relations"].toArray().size(), 4);
}

void TstExportWorker::atomicFailureAndCancel()
{
    QTemporaryDir dir;
    const auto output = dir.filePath("existing.json");
    { QFile file(output); QVERIFY(file.open(QIODevice::WriteOnly)); file.write("original"); }
    const auto checkOriginal = [&] {
        QFile file(output);
        if (!file.open(QIODevice::ReadOnly)) return QByteArray();
        return file.readAll();
    };
    ExportWorker worker;
    QSignalSpy failed(&worker, &ExportWorker::exportFailed);
    worker.setSourceFiles({QStringLiteral(SAMPLE_OSM_PATH), dir.filePath("missing.osm")});
    worker.setOutputFile(output); worker.run();
    QCOMPARE(failed.size(), 1); QCOMPARE(checkOriginal(), QByteArray("original"));
    ExportWorker cancelled;
    QSignalSpy cancelFailed(&cancelled, &ExportWorker::exportFailed);
    cancelled.setSourceFiles({QStringLiteral(SAMPLE_OSM_PATH), QStringLiteral(SAMPLE_OSM_PATH)});
    cancelled.setOutputFile(output);
    connect(&cancelled, &ExportWorker::progressChanged, &cancelled, [&] { cancelled.cancel(); });
    cancelled.run();
    QCOMPARE(cancelFailed.size(), 1);
    QCOMPARE(cancelFailed[0][0].toString(), QStringLiteral("导出已取消"));
    QCOMPARE(checkOriginal(), QByteArray("original"));
    ExportWorker empty;
    QSignalSpy emptyFailed(&empty, &ExportWorker::exportFailed);
    empty.setOutputFile(output); empty.run(); QCOMPARE(emptyFailed.size(), 1);
    const auto source = dir.filePath("source.osmx");
    QVERIFY(runExport(QStringLiteral(SAMPLE_OSM_PATH), source).ok);
    const auto self = runExport(source, source);
    QVERIFY(!self.ok); QCOMPARE(readOsmxOrFail(source).nodes.size(), 4);
}

QTEST_APPLESS_MAIN(TstExportWorker)
#include "tst_exportworker.moc"
// ============================================================================
// tst_exportworker.cpp —— 导出工作流测试（Qt Test）
// 所属：tests（经 ctest 运行；直接编译 src/app/exportworker.cpp）
//
// 作用：覆盖 osm→osmx、osm→json、osmx→osmx、osmx→json 四条往返、源文件缺失报错、
//       输出目录不存在报错、取消返回"导出已取消"、JSON 导出进度必达 100。
// 思路：对真实文件做往返验证；样例输入路径由 CMake 以 SAMPLE_OSM_PATH
//       宏注入（指向 data/sample/sample.osm）。
// 调用：由 tests/CMakeLists.txt 注册为 ctest 用例。
// ============================================================================

#include "exportworker.h"
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonArray>
#include "io/datacache.h"

#include "io/format/osmbinaryreader.h"
#include "io/format/navdata.h"
#include "io/format/navreader.h"
#include "data/osm/osmdata.h"

#include <QJsonDocument>
#include <QJsonObject>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QScopeGuard>
#include <QtTest>
#include <algorithm>
#include <QDateTime>

using QL1S = QLatin1String;

// 样例文件路径由 CMake 定义（tests/CMakeLists.txt）
#ifndef SAMPLE_OSM_PATH
#error "SAMPLE_OSM_PATH must be defined by CMake"
#endif

namespace {

struct ExportResult {
    bool ok = false;
    QString message;
    QString outputPath;
    double elapsedMs = 0;
};

// 同步执行导出（run() 直接调用，信号同步发出）
ExportResult runExport(const QString &source, const QString &output)
{
    ExportWorker worker;
    QSignalSpy okSpy(&worker, &ExportWorker::exportFinished);
    QSignalSpy failSpy(&worker, &ExportWorker::exportFailed);
    worker.setSourceFile(source);
    worker.setOutputFile(output);
    worker.run();
    ExportResult result;
    if (okSpy.count() == 1) {
        result.ok = true;
        result.outputPath = okSpy.at(0).at(0).toString();
        result.elapsedMs = okSpy.at(0).at(1).toDouble();
    } else if (failSpy.count() == 1) {
        result.message = failSpy.at(0).at(0).toString();
    }
    return result;
}

osm::OsmData readOsmxOrFail(const QString &path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return osm::OsmData{};
    osm::OsmData data;
    QString error;
    osm::io::OsmBinaryReader reader;
    if (!reader.read(file, data, &error))
        qWarning() << "read failed:" << error;
    return data;
}

} // namespace

class TstExportWorker : public QObject
{
    Q_OBJECT
private slots:
    void geoJsonSnapshotsAndCancel();
    void cachedSourceAndInvalidation();
    void mergeReferencesAndDeduplicate();
    void mergedMetadataUsesLatestKnownSource();
    void atomicFailureAndCancel();
    void exportOsmToOsmx();
    void exportOsmToJson();
    void exportOsmToOsmnav();
    void exportOsmxToOsmx();
    void exportOsmxToJson();
    void missingSourceFails();
    void invalidOutputDirFails();
    void cancelFailsWithCancelMessage();
    void jsonExportReportsWriteProgress();
};

void TstExportWorker::mergedMetadataUsesLatestKnownSource()
{
    QTemporaryDir dir;
    QStringList paths;
    const QStringList dates{QStringLiteral("2025-01-01T00:00:00Z"), QStringLiteral("2026-01-01T00:00:00Z")};
    for (int i = 0; i < 2; ++i) {
        const auto path = dir.filePath(QStringLiteral("source%1.osm").arg(i));
        QFile file(path); QVERIFY(file.open(QIODevice::WriteOnly));
        file.write(QStringLiteral("<osm><node id=\"1\" lat=\"30\" lon=\"114\" timestamp=\"%1\"/></osm>").arg(dates[i]).toUtf8());
        file.close(); paths << path;
    }
    for (int order = 0; order < 2; ++order) {
        if (order) std::reverse(paths.begin(), paths.end());
        ExportWorker worker; worker.setSourceFiles(paths);
        const auto output = dir.filePath(QStringLiteral("merged%1.osmx").arg(order)); worker.setOutputFile(output);
        QSignalSpy success(&worker, &ExportWorker::exportFinished); worker.run(); QCOMPARE(success.size(), 1);
        const auto data = readOsmxOrFail(output); QCOMPARE(data.nodes.size(), 1);
        QCOMPARE(data.nodes[1].timestampMs, QDateTime::fromString(dates[1], Qt::ISODate).toMSecsSinceEpoch());
    }
}

void TstExportWorker::exportOsmToOsmx()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString outPath = dir.filePath(QStringLiteral("out.osmx"));
    const ExportResult r = runExport(QStringLiteral(SAMPLE_OSM_PATH), outPath);
    QVERIFY2(r.ok, qPrintable(r.message));

    const osm::OsmData data = readOsmxOrFail(outPath);
    QCOMPARE(data.nodes.size(), 4);
    QCOMPARE(data.ways.size(), 1);
    QCOMPARE(data.relations.size(), 1);
    QCOMPARE(data.sourceFile, QStringLiteral(SAMPLE_OSM_PATH));
}

void TstExportWorker::exportOsmToJson()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString outPath = dir.filePath(QStringLiteral("out.json"));
    const ExportResult r = runExport(QStringLiteral(SAMPLE_OSM_PATH), outPath);
    QVERIFY2(r.ok, qPrintable(r.message));

    QFile file(outPath);
    QVERIFY(file.open(QIODevice::ReadOnly));
    QJsonParseError parseError;
    const QJsonDocument doc = QJsonDocument::fromJson(file.readAll(), &parseError);
    QCOMPARE(parseError.error, QJsonParseError::NoError);
    const QJsonObject root = doc.object();
    QCOMPARE(root.value(QL1S("nodes")).toArray().size(), 4);
    QCOMPARE(root.value(QL1S("ways")).toArray().size(), 1);
    QCOMPARE(root.value(QL1S("relations")).toArray().size(), 1);
}

void TstExportWorker::exportOsmToOsmnav()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString outPath = dir.filePath(QStringLiteral("out.osmnav"));
    const ExportResult r = runExport(QStringLiteral(SAMPLE_OSM_PATH), outPath);
    QVERIFY2(r.ok, qPrintable(r.message));

    QFile file(outPath);
    QVERIFY(file.open(QIODevice::ReadOnly));
    osm::nav::NavDataset dataset;
    osm::nav::NavIndex index;
    QString error;
    QVERIFY2(osm::nav::NavReader().read(file, dataset, &index, &error), qPrintable(error));
    QCOMPARE(dataset.roads.size(), 1);
    QCOMPARE(dataset.pois.size(), 1);
    QCOMPARE(dataset.roads.first().sourceWayId, qint64(2001));
    QCOMPARE(dataset.pois.first().sourceNodeId, qint64(1004));
    QVERIFY(index.findRoad(2001));
    QVERIFY(index.findPoi(1004));
}

void TstExportWorker::exportOsmxToOsmx()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    // 先把样例转成 .osmx，再以 .osmx 为源导出，验证等价性
    const QString first = dir.filePath(QStringLiteral("first.osmx"));
    const ExportResult r1 = runExport(QStringLiteral(SAMPLE_OSM_PATH), first);
    QVERIFY2(r1.ok, qPrintable(r1.message));

    const QString second = dir.filePath(QStringLiteral("second.osmx"));
    const ExportResult r2 = runExport(first, second);
    QVERIFY2(r2.ok, qPrintable(r2.message));

    const osm::OsmData data = readOsmxOrFail(second);
    QCOMPARE(data.nodes.size(), 4);
    QCOMPARE(data.ways.size(), 1);
    QCOMPARE(data.relations.size(), 1);
    QCOMPARE(data.ways.value(2001).nodeIds, (QVector<qint64>{1001, 1002, 1003, 1004}));
}

void TstExportWorker::exportOsmxToJson()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    // GUI 的"导入 .osmx → 导出 JSON"路径：先转成 .osmx，再以 .osmx 为源导出
    const QString osmxPath = dir.filePath(QStringLiteral("source.osmx"));
    const ExportResult r1 = runExport(QStringLiteral(SAMPLE_OSM_PATH), osmxPath);
    QVERIFY2(r1.ok, qPrintable(r1.message));

    const QString jsonPath = dir.filePath(QStringLiteral("out.json"));
    const ExportResult r2 = runExport(osmxPath, jsonPath);
    QVERIFY2(r2.ok, qPrintable(r2.message));

    QFile file(jsonPath);
    QVERIFY(file.open(QIODevice::ReadOnly));
    QJsonParseError parseError;
    const QJsonDocument doc = QJsonDocument::fromJson(file.readAll(), &parseError);
    QCOMPARE(parseError.error, QJsonParseError::NoError);
    const QJsonObject root = doc.object();
    QCOMPARE(root.value(QL1S("nodes")).toArray().size(), 4);
    QCOMPARE(root.value(QL1S("ways")).toArray().size(), 1);
    QCOMPARE(root.value(QL1S("relations")).toArray().size(), 1);
    // source_file 记录"这一次导出的源"：.osmx 路径
    QCOMPARE(root.value(QL1S("source_file")).toString(), osmxPath);
}

void TstExportWorker::missingSourceFails()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const ExportResult r = runExport(dir.filePath(QStringLiteral("不存在.osm")),
                                     dir.filePath(QStringLiteral("out.osmx")));
    QVERIFY(!r.ok);
    QVERIFY(!r.message.isEmpty());
    QVERIFY(!QFileInfo::exists(dir.filePath(QStringLiteral("out.osmx"))));
}

void TstExportWorker::invalidOutputDirFails()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const ExportResult r = runExport(QStringLiteral(SAMPLE_OSM_PATH),
                                     dir.filePath(QStringLiteral("不存在目录/out.osmx")));
    QVERIFY(!r.ok);
    QVERIFY(!r.message.isEmpty());
}

void TstExportWorker::cancelFailsWithCancelMessage()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    ExportWorker worker;
    QSignalSpy failSpy(&worker, &ExportWorker::exportFailed);
    worker.setSourceFile(QStringLiteral(SAMPLE_OSM_PATH));
    worker.setOutputFile(dir.filePath(QStringLiteral("out.osmx")));
    worker.cancel();
    worker.run();
    QCOMPARE(failSpy.count(), 1);
    QCOMPARE(failSpy.at(0).at(0).toString(), QStringLiteral("导出已取消"));
}

void TstExportWorker::jsonExportReportsWriteProgress()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    ExportWorker worker;
    QSignalSpy progressSpy(&worker, &ExportWorker::progressChanged);
    QSignalSpy okSpy(&worker, &ExportWorker::exportFinished);
    worker.setSourceFile(QStringLiteral(SAMPLE_OSM_PATH));
    worker.setOutputFile(dir.filePath(QStringLiteral("out.json")));
    worker.run();
    QCOMPARE(okSpy.count(), 1);
    // 解析与写入阶段均上报进度，最终到 100
    QVERIFY(progressSpy.count() > 0);
    const int last = progressSpy.at(progressSpy.count() - 1).at(0).toInt();
    QCOMPARE(last, 100);
}


void TstExportWorker::mergeReferencesAndDeduplicate()
{
    QTemporaryDir dir;
    auto fixture = [&](QString name, int lon) {
        auto path = dir.filePath(name);
        QFile file(path);
        if (!file.open(QIODevice::WriteOnly)) return QString{};
        file.write(QStringLiteral(
            "<osm version=\"0.6\"><node id=\"1\" lat=\"30\" lon=\"%1\"/>"
            "<node id=\"2\" lat=\"31\" lon=\"110\"/>"
            "<way id=\"10\"><nd ref=\"1\"/><nd ref=\"2\"/><nd ref=\"-1\"/></way>"
            "<relation id=\"20\"><member type=\"way\" ref=\"10\" role=\"outer\"/>"
            "<member type=\"relation\" ref=\"21\" role=\"child\"/></relation>"
            "<relation id=\"21\"><member type=\"relation\" ref=\"20\" role=\"parent\"/>"
            "<member type=\"node\" ref=\"1\" role=\"label\"/></relation></osm>").arg(lon).toUtf8());
        return path;
    };
    const auto a = fixture("a.osm", 110);
    const auto b = fixture("b.osm", 114);
    const auto intermediate = dir.filePath("b.osmx");
    QVERIFY(runExport(b, intermediate).ok);
    ExportWorker worker;
    QSignalSpy ok(&worker, &ExportWorker::exportFinished);
    QSignalSpy failed(&worker, &ExportWorker::exportFailed);
    QSignalSpy progress(&worker, &ExportWorker::progressChanged);
    const auto output = dir.filePath("merged.osmx");
    worker.setSourceFiles({a, intermediate, a}); // mixed input + identical file dedup
    worker.setOutputFile(output);
    worker.run();
    QVERIFY2(ok.size() == 1, failed.isEmpty() ? "no result" : qPrintable(failed[0][0].toString()));
    const auto data = readOsmxOrFail(output);
    QCOMPARE(data.nodes.size(), 3);
    QCOMPARE(data.ways.size(), 2);
    QCOMPARE(data.relations.size(), 4);
    QCOMPARE(data.bounds.minLon, 110.0);
    QCOMPARE(data.bounds.maxLon, 114.0);
    QVERIFY(!data.nodes.contains(-1)); // must remain a dangling reference
    for (const auto &way : data.ways) {
        QVERIFY(data.nodes.contains(way.nodeIds[0]));
        QCOMPARE(way.nodeIds[1], qint64(2));
        QCOMPARE(way.nodeIds[2], qint64(-1));
    }
    for (const auto &relation : data.relations) {
        if (relation.members[0].type == osm::RelationMember::Type::Way) {
            const auto &way = data.ways[relation.members[0].ref];
            QVERIFY(way.id != 0);
            const auto &child = data.relations[relation.members[1].ref];
            QCOMPARE(child.members[0].ref, relation.id);
            QCOMPARE(child.members[1].ref, way.nodeIds[0]);
        }
    }
    int previous = -1;
    for (const auto &args : progress) { QVERIFY(args[0].toInt() >= previous); previous = args[0].toInt(); }
    QCOMPARE(previous, 100);
    const auto json = dir.filePath("merged.json");
    ExportWorker jsonWorker;
    QSignalSpy jsonOk(&jsonWorker, &ExportWorker::exportFinished);
    jsonWorker.setSourceFiles({a, intermediate}); jsonWorker.setOutputFile(json); jsonWorker.run();
    QCOMPARE(jsonOk.size(), 1);
    QFile jsonFile(json); QVERIFY(jsonFile.open(QIODevice::ReadOnly));
    const auto root = QJsonDocument::fromJson(jsonFile.readAll()).object();
    QCOMPARE(root["nodes"].toArray().size(), 3);
    QCOMPARE(root["relations"].toArray().size(), 4);
}

void TstExportWorker::atomicFailureAndCancel()
{
    QTemporaryDir dir;
    const auto output = dir.filePath("existing.json");
    { QFile file(output); QVERIFY(file.open(QIODevice::WriteOnly)); file.write("original"); }
    const auto checkOriginal = [&] {
        QFile file(output);
        if (!file.open(QIODevice::ReadOnly)) return QByteArray();
        return file.readAll();
    };
    ExportWorker worker;
    QSignalSpy failed(&worker, &ExportWorker::exportFailed);
    worker.setSourceFiles({QStringLiteral(SAMPLE_OSM_PATH), dir.filePath("missing.osm")});
    worker.setOutputFile(output); worker.run();
    QCOMPARE(failed.size(), 1); QCOMPARE(checkOriginal(), QByteArray("original"));
    ExportWorker cancelled;
    QSignalSpy cancelFailed(&cancelled, &ExportWorker::exportFailed);
    cancelled.setSourceFiles({QStringLiteral(SAMPLE_OSM_PATH), QStringLiteral(SAMPLE_OSM_PATH)});
    cancelled.setOutputFile(output);
    connect(&cancelled, &ExportWorker::progressChanged, &cancelled, [&] { cancelled.cancel(); });
    cancelled.run();
    QCOMPARE(cancelFailed.size(), 1);
    QCOMPARE(cancelFailed[0][0].toString(), QStringLiteral("导出已取消"));
    QCOMPARE(checkOriginal(), QByteArray("original"));
    ExportWorker empty;
    QSignalSpy emptyFailed(&empty, &ExportWorker::exportFailed);
    empty.setOutputFile(output); empty.run(); QCOMPARE(emptyFailed.size(), 1);
    const auto source = dir.filePath("source.osmx");
    QVERIFY(runExport(QStringLiteral(SAMPLE_OSM_PATH), source).ok);
    const auto self = runExport(source, source);
    QVERIFY(!self.ok); QCOMPARE(readOsmxOrFail(source).nodes.size(), 4);
}

void TstExportWorker::cachedSourceAndInvalidation()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const auto source = dir.filePath("cached.osm");
    QFile file(source);
    QVERIFY(file.open(QIODevice::WriteOnly));
    file.write("cache-only fixture");
    file.close();
    auto cached = std::make_shared<osm::OsmData>();
    cached->addNode({77, 30, 110, {{"name", "Cached node"}}});
    const auto cleanup = qScopeGuard([] { osm::io::discardParsedData(); });
    if (!osm::io::retainParsedData(source, cached)) QSKIP("Memory budget disables cache");
    const auto output = dir.filePath("cached.osmx");
    // An unparseable fixture proves reuse of a previously successful parse.
    QVERIFY(runExport(source, output).ok);
    const auto exported = readOsmxOrFail(output);
    QCOMPARE(exported.nodes.size(), 1);
    QCOMPARE(exported.nodes.value(77).tags.first().value, QString("Cached node"));
    QVERIFY(osm::io::cachedParsedData(source));
    QCOMPARE(cached->nodes.size(), 1);
    QVERIFY(file.open(QIODevice::Append));
    file.write("changed");
    file.close();
    QVERIFY(!osm::io::cachedParsedData(source));
    QVERIFY(!runExport(source, output).ok);
    QCOMPARE(readOsmxOrFail(output).nodes.size(), 1);
}

void TstExportWorker::geoJsonSnapshotsAndCancel()
{
    QTemporaryDir dir;
    const auto output=dir.filePath("out.geojson");
    auto first=std::make_shared<osm::OsmData>();
    osm::Node n; n.id=77; n.lon=114; n.lat=30;
    n.tags.append(osm::Tag{"name","已应用的站名"}); first->addNode(n);
    auto second=std::make_shared<osm::OsmData>();
    n.lon=115; n.tags[0].value="第二来源"; second->addNode(n);
    auto setup=[&](ExportWorker &worker) {
        worker.setSourceFiles({"layer-A","layer-B"});
        worker.setSnapshots({{"layer-A",first},{"layer-B",second}});
        worker.setOutputFile(output);
    };
    ExportWorker worker; setup(worker);
    QSignalSpy ok(&worker,&ExportWorker::exportFinished);
    worker.run(); QCOMPARE(ok.count(),1);
    QFile file(output); QVERIFY(file.open(QIODevice::ReadOnly));
    const auto original=file.readAll(); file.close();
    const auto features=QJsonDocument::fromJson(original).object()["features"].toArray();
    QCOMPARE(features.size(),2);
    QVERIFY(features[0].toObject()["id"]!=features[1].toObject()["id"]);
    QCOMPARE(features[0].toObject()["properties"].toObject()["name"].toString(),QString("已应用的站名"));
    QCOMPARE(features[1].toObject()["geometry"].toObject()["coordinates"].toArray()[0].toDouble(),115.);
    ExportWorker interrupted; setup(interrupted);
    connect(&interrupted,&ExportWorker::progressChanged,&interrupted,[&](int percent){ if(percent>0) interrupted.cancel(); });
    QSignalSpy failed(&interrupted,&ExportWorker::exportFailed);
    interrupted.run(); QCOMPARE(failed.count(),1);
    QVERIFY(file.open(QIODevice::ReadOnly)); QCOMPARE(file.readAll(),original);
}

QTEST_APPLESS_MAIN(TstExportWorker)
#include "tst_exportworker.moc"
