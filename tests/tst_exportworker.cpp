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
#include "data/osm/osmdata.h"

#include <QJsonDocument>
#include <QJsonObject>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QtTest>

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
    void exportOsmToOsmx();
    void exportOsmToJson();
    void exportOsmxToOsmx();
    void exportOsmxToJson();
    void missingSourceFails();
    void invalidOutputDirFails();
    void cancelFailsWithCancelMessage();
    void jsonExportReportsWriteProgress();
};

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

QTEST_APPLESS_MAIN(TstExportWorker)
#include "tst_exportworker.moc"
