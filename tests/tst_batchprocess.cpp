#include "batchprocessworker.h"

#include "io/format/osmbinaryreader.h"

#include <QFile>
#include <QFileInfo>
#include <QTemporaryDir>
#include <QtTest>

class TestBatchProcess : public QObject
{
    Q_OBJECT

private slots:
    void processesMultipleLayersAndWritesReport();
    void cleansTransformsAndWritesLayer();
};

namespace {

BatchLayerInput inputFor(const QString &path, const QString &id)
{
    BatchLayerInput input;
    input.layerId = id;
    input.displayName = QFileInfo(path).fileName();
    input.sourcePath = path;
    return input;
}

std::shared_ptr<BatchProcessResult> runWorker(BatchProcessWorker &worker)
{
    std::shared_ptr<BatchProcessResult> result;
    QObject::connect(&worker, &BatchProcessWorker::finished,
                     [&result](const std::shared_ptr<BatchProcessResult> &value) {
                         result = value;
                     });
    worker.run();
    return result;
}

} // namespace

void TestBatchProcess::processesMultipleLayersAndWritesReport()
{
    QTemporaryDir directory;
    QVERIFY(directory.isValid());

    BatchProcessWorker worker;
    worker.setLayers({
        inputFor(QStringLiteral(SAMPLE_OSM_PATH), QStringLiteral("sample")),
        inputFor(QStringLiteral(TOPOLOGY_SAMPLE_PATH), QStringLiteral("topology"))
    });

    BatchProcessOptions options;
    options.topology = true;
    options.attributes = true;
    options.quality = true;
    options.reportPath = directory.filePath(QStringLiteral("batch.csv"));
    worker.setOptions(options);

    const auto result = runWorker(worker);
    QVERIFY(result);
    QCOMPARE(result->layers.size(), 2);
    QCOMPARE(result->succeeded, 2);
    QCOMPARE(result->failed, 0);
    QVERIFY(result->layers.at(0).qualityAvailable);
    QVERIFY(result->layers.at(1).qualityAvailable);
    QVERIFY(result->layers.at(1).danglingEdges > 0);

    QFile report(options.reportPath);
    QVERIFY(report.open(QIODevice::ReadOnly));
    const QByteArray content = report.readAll();
    QVERIFY(content.startsWith("\xEF\xBB\xBF"));
    const QString text = QString::fromUtf8(content);
    QVERIFY(text.contains(QStringLiteral("质量总分")));
    QVERIFY(text.contains(QFileInfo(QStringLiteral(SAMPLE_OSM_PATH)).fileName()));
    QVERIFY(text.contains(QFileInfo(QStringLiteral(TOPOLOGY_SAMPLE_PATH)).fileName()));
}

void TestBatchProcess::cleansTransformsAndWritesLayer()
{
    QTemporaryDir directory;
    QVERIFY(directory.isValid());

    BatchProcessWorker worker;
    worker.setLayers({inputFor(QStringLiteral(TOPOLOGY_SAMPLE_PATH),
                               QStringLiteral("topology"))});
    BatchProcessOptions options;
    options.topology = true;
    options.attributes = true;
    options.quality = true;
    options.clean = true;
    options.writeProcessed = true;
    options.outputFormat = QStringLiteral("osmx");
    options.outputDirectory = directory.filePath(QStringLiteral("outputs"));
    options.targetCrs = QStringLiteral("EPSG:3857");
    options.reportPath = directory.filePath(QStringLiteral("clean.csv"));
    worker.setOptions(options);

    const auto result = runWorker(worker);
    QVERIFY(result);
    QCOMPARE(result->layers.size(), 1);
    QCOMPARE(result->succeeded, 1);
    const auto &layer = result->layers.first();
    QVERIFY(layer.ok);
    QVERIFY(layer.cleaned);
    QVERIFY(layer.repairs > 0);
    QVERIFY(layer.transformed);
    QCOMPARE(layer.targetCrs, QStringLiteral("EPSG:3857"));
    QVERIFY(QFileInfo::exists(layer.outputPath));

    QFile output(layer.outputPath);
    QVERIFY(output.open(QIODevice::ReadOnly));
    osm::io::OsmBinaryReader reader;
    osm::OsmData data;
    QString error;
    QVERIFY2(reader.read(output, data, &error), qPrintable(error));
    bool projected = false;
    for (const auto &node : std::as_const(data.nodes))
        projected = projected || std::abs(node.lon) > 1000000.0;
    QVERIFY(projected);

    QFile report(options.reportPath);
    QVERIFY(report.open(QIODevice::ReadOnly));
    QVERIFY(QString::fromUtf8(report.readAll()).contains(QStringLiteral("EPSG:3857")));
}

QTEST_MAIN(TestBatchProcess)
#include "tst_batchprocess.moc"
