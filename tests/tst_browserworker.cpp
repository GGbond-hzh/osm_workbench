#include "browser/browserworker.h"
#include "support/spatialitefixture.h"

#include "io/provider/DataProviderCatalog.h"
#include "io/provider/DataProviderRegistry.h"

#include <QTemporaryDir>
#include <QtTest>

using namespace app;
using namespace core;

class TestBrowserWorker : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase();
    void sqliteListing();
    void sqliteTableMetadata();
    void unknownProvider();
    void postgresValidationDoesNotLeakPassword();

private:
    QTemporaryDir mTempDir;
    QString mFixture;
    QString mProbeError;
};

void TestBrowserWorker::initTestCase()
{
    QVERIFY(mTempDir.isValid());
    if (!test_support::probeSpatialite(&mProbeError))
        QSKIP(qPrintable(mProbeError));

    mFixture = mTempDir.filePath(QStringLiteral("worker.sqlite"));
    QString error;
    QVERIFY2(test_support::createSpatialiteFixture(mFixture, &error), qPrintable(error));
}

void TestBrowserWorker::sqliteListing()
{
    BrowserWorker worker;
    worker.setProviderRegistry(&core::DataProviderRegistry::instance());
    QSignalSpy spy(&worker, &BrowserWorker::sqliteLayersListed);

    SqliteCatalogRequest request;
    request.path = mFixture;
    worker.listSqlite(7, request);

    QCOMPARE(spy.count(), 1);
    const QList<QVariant> args = spy.takeFirst();
    QCOMPARE(args.at(0).toULongLong(), quint64(7));
    QCOMPARE(args.at(2).toString(), QString());

    const auto layers = args.at(1).value<QVector<core::DataProviderLayerInfo>>();
    QCOMPARE(layers.size(), 4);
    QStringList names;
    for (const auto &layer : layers)
        names.append(layer.name);
    names.sort();
    QCOMPARE(names, (QStringList{ QStringLiteral("nokey"),
                                  QStringLiteral("parcels"),
                                  QStringLiteral("plain"),
                                  QStringLiteral("roads") }));
}

void TestBrowserWorker::sqliteTableMetadata()
{
    BrowserWorker worker;
    worker.setProviderRegistry(&core::DataProviderRegistry::instance());
    QSignalSpy spy(&worker, &BrowserWorker::tableMetadataLoaded);

    TableMetadataRequest request;
    request.providerKey = QStringLiteral("sqlite");
    request.path = mFixture;
    request.layer = QStringLiteral("roads");
    request.geometryColumn = QStringLiteral("geom");
    request.keyColumn = QStringLiteral("fid");
    worker.loadTableMetadata(11, request);

    QCOMPARE(spy.count(), 1);
    const QList<QVariant> args = spy.takeFirst();
    QCOMPARE(args.at(0).toULongLong(), quint64(11));

    const auto layer = args.at(1).value<core::DataProviderLayerInfo>();
    QCOMPARE(layer.name, QStringLiteral("roads"));
    QCOMPARE(layer.wkbType, WkbType::LineString);
    QCOMPARE(layer.crs.authId(), QStringLiteral("EPSG:4326"));

    const auto metadata = args.at(2).value<BrowserTableMetadata>();
    QVERIFY2(metadata.error.isEmpty(), qPrintable(metadata.error));
    QCOMPARE(metadata.wkbTypeName, QStringLiteral("LineString"));
    QCOMPARE(metadata.crsAuthId, QStringLiteral("EPSG:4326"));
    QCOMPARE(metadata.fields.size(), 3);
    QCOMPARE(metadata.fields.at(0).name, QStringLiteral("name"));
    QCOMPARE(metadata.fields.at(0).typeName, QStringLiteral("string"));
    QCOMPARE(metadata.fields.at(1).name, QStringLiteral("lanes"));
    QCOMPARE(metadata.fields.at(1).typeName, QStringLiteral("int64"));
    QCOMPARE(metadata.fields.at(2).name, QStringLiteral("built"));
    QCOMPARE(metadata.fields.at(2).typeName, QStringLiteral("datetime"));
}

void TestBrowserWorker::unknownProvider()
{
    BrowserWorker worker;
    worker.setProviderRegistry(&core::DataProviderRegistry::instance());
    QSignalSpy spy(&worker, &BrowserWorker::tableMetadataLoaded);

    TableMetadataRequest request;
    request.providerKey = QStringLiteral("oracle");
    request.layer = QStringLiteral("roads");
    worker.loadTableMetadata(3, request);

    QCOMPARE(spy.count(), 1);
    const QList<QVariant> args = spy.takeFirst();
    QCOMPARE(args.at(0).toULongLong(), quint64(3));
    const auto metadata = args.at(2).value<BrowserTableMetadata>();
    QVERIFY(!metadata.error.isEmpty());
    QVERIFY(metadata.error.contains(QStringLiteral("oracle")));
}

void TestBrowserWorker::postgresValidationDoesNotLeakPassword()
{
    BrowserWorker worker;
    worker.setProviderRegistry(&core::DataProviderRegistry::instance());
    QSignalSpy spy(&worker, &BrowserWorker::postgresLayersListed);

    PostgresCatalogRequest request;
    request.host = QStringLiteral("localhost");
    request.port = 5432;
    request.database.clear();
    request.userName = QStringLiteral("alice");
    request.password = QStringLiteral("topsecret");
    worker.listPostgres(5, request);

    QCOMPARE(spy.count(), 1);
    const QList<QVariant> args = spy.takeFirst();
    QCOMPARE(args.at(0).toULongLong(), quint64(5));
    QVERIFY(args.at(1).value<QVector<core::DataProviderLayerInfo>>().isEmpty());
    const QString error = args.at(2).toString();
    QVERIFY(!error.isEmpty());
    QVERIFY(!error.contains(QStringLiteral("topsecret")));
}

QTEST_GUILESS_MAIN(TestBrowserWorker)

#include "tst_browserworker.moc"
