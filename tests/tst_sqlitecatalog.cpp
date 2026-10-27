#include "support/spatialitefixture.h"

#include "io/provider/DataProviderCatalog.h"
#include "io/provider/DataSourceURI.h"
#include "io/provider/SqliteDataProvider.h"

#include <QFile>
#include <QHash>
#include <QTemporaryDir>
#include <QUrl>
#include <QtTest>

#include <algorithm>
#include <utility>

using namespace core;

class TestSqliteCatalog : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase();
    void factoryValidatesPath();
    void listsSpatialLayers();
    void rejectsMissingFile();
    void listsPlainTablesWithoutSpatialite();

private:
    QTemporaryDir mTempDir;
    QString mFixture;
    QString mProbeError;
};

void TestSqliteCatalog::initTestCase()
{
    QVERIFY(mTempDir.isValid());
    if (!test_support::probeSpatialite(&mProbeError))
        QSKIP(qPrintable(mProbeError));

    mFixture = mTempDir.filePath(QStringLiteral("catalog.sqlite"));
    QString error;
    QVERIFY2(test_support::createSpatialiteFixture(mFixture, &error), qPrintable(error));
}

void TestSqliteCatalog::factoryValidatesPath()
{
    QString error;
    const auto missingPath = SqliteDataProvider::createCatalog(DataSourceURI(), &error);
    QVERIFY(!missingPath);
    QVERIFY(error.contains(QStringLiteral("路径")));

    error.clear();
    const auto deferred = SqliteDataProvider::createCatalog(
        DataSourceURI(QStringLiteral("sqlite:///does/not/exist.sqlite")), &error);
    QVERIFY2(deferred, qPrintable(error));
    QVERIFY(error.isEmpty());
}

void TestSqliteCatalog::listsSpatialLayers()
{
    DataSourceURI uri;
    uri.setProviderKey(QStringLiteral("sqlite"));
    uri.setPath(mFixture);

    QString error;
    const auto catalog = SqliteDataProvider::createCatalog(uri, &error);
    QVERIFY2(catalog, qPrintable(error));

    QVector<DataProviderLayerInfo> layers;
    QVERIFY2(catalog->listLayers(&layers, &error), qPrintable(error));
    // 3 张空间表 + 1 张属性表（plain）：目录要能看到库里的所有表，属性表可浏览
    // 但不能当图层导入。
    QCOMPARE(layers.size(), 4);

    QHash<QString, DataProviderLayerInfo> byName;
    for (const DataProviderLayerInfo &layer : std::as_const(layers))
        byName.insert(layer.name, layer);
    QVERIFY(byName.contains(QStringLiteral("roads")));
    QVERIFY(byName.contains(QStringLiteral("parcels")));
    QVERIFY(byName.contains(QStringLiteral("nokey")));
    QVERIFY(byName.contains(QStringLiteral("plain")));

    const DataProviderLayerInfo roads = byName.value(QStringLiteral("roads"));
    QCOMPARE(roads.geometryColumn, QStringLiteral("geom"));
    QCOMPARE(roads.keyColumn, QStringLiteral("fid"));
    QCOMPARE(roads.wkbType, WkbType::LineString);
    QCOMPARE(roads.crs.authId(), QStringLiteral("EPSG:4326"));
    QVERIFY(roads.issue.isEmpty());

    const DataProviderLayerInfo parcels = byName.value(QStringLiteral("parcels"));
    QCOMPARE(parcels.geometryColumn, QStringLiteral("shape"));
    QCOMPARE(parcels.keyColumn, QStringLiteral("parcel_id"));
    QCOMPARE(parcels.wkbType, WkbType::Polygon);
    QCOMPARE(parcels.crs.authId(), QStringLiteral("EPSG:3857"));
    QVERIFY(parcels.issue.isEmpty());

    const DataProviderLayerInfo nokey = byName.value(QStringLiteral("nokey"));
    QVERIFY(nokey.keyColumn.isEmpty());
    QVERIFY(!nokey.issue.isEmpty());
    QCOMPARE(nokey.wkbType, WkbType::Point);
    QCOMPARE(nokey.crs.authId(), QStringLiteral("EPSG:4326"));

    // 属性表：spatial=false，不带几何列与主键提示，可以浏览/拖入但不可导入图层
    const DataProviderLayerInfo plain = byName.value(QStringLiteral("plain"));
    QVERIFY(!plain.spatial);
    QVERIFY(plain.geometryColumn.isEmpty());
    QVERIFY(plain.issue.isEmpty());
}

void TestSqliteCatalog::rejectsMissingFile()
{
    const QString missing = mTempDir.filePath(QStringLiteral("missing.sqlite"));
    DataSourceURI uri;
    uri.setProviderKey(QStringLiteral("sqlite"));
    uri.setPath(missing);

    QString error;
    const auto catalog = SqliteDataProvider::createCatalog(uri, &error);
    QVERIFY2(catalog, qPrintable(error));
    QVector<DataProviderLayerInfo> layers;
    QVERIFY(!catalog->listLayers(&layers, &error));
    QVERIFY(error.contains(QStringLiteral("不存在")));
}

void TestSqliteCatalog::listsPlainTablesWithoutSpatialite()
{
    const QString path = mTempDir.filePath(QStringLiteral("plain.sqlite"));
    sqlite3 *db = nullptr;
    QCOMPARE(sqlite3_open(QFile::encodeName(path).constData(), &db), SQLITE_OK);
    QString error;
    QVERIFY(test_support::execSqlite(
        db, QStringLiteral("CREATE TABLE t (id INTEGER PRIMARY KEY, value TEXT);"), &error));
    sqlite3_close(db);

    DataSourceURI uri;
    uri.setProviderKey(QStringLiteral("sqlite"));
    uri.setPath(path);
    error.clear();
    const auto catalog = SqliteDataProvider::createCatalog(uri, &error);
    QVERIFY2(catalog, qPrintable(error));

    // 没有 geometry_columns 的普通库不再整体报错：目录里列出属性表，
    // 由 UI 侧按 spatial=false 拒绝导入并给出提示。
    QVector<DataProviderLayerInfo> layers;
    QVERIFY2(catalog->listLayers(&layers, &error), qPrintable(error));
    QCOMPARE(layers.size(), 1);
    QCOMPARE(layers.first().name, QStringLiteral("t"));
    QVERIFY(!layers.first().spatial);
    QVERIFY(layers.first().issue.isEmpty());
}

QTEST_GUILESS_MAIN(TestSqliteCatalog)

#include "tst_sqlitecatalog.moc"
