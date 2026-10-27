#include "io/provider/DataSourceURI.h"
#include "io/provider/DataProviderCatalog.h"
#include "io/provider/PostgresDataProvider.h"

#include <QCoreApplication>
#include <QHash>
#include <QSqlDatabase>
#include <QSqlError>
#include <QSqlQuery>
#include <QUrl>
#include <QtTest>

#include <utility>

using namespace core;

namespace {

QString quoteIdentifier(const QString &identifier)
{
    QString escaped = identifier;
    escaped.replace(QLatin1Char('"'), QStringLiteral("\"\""));
    return QLatin1Char('"') + escaped + QLatin1Char('"');
}

} // namespace

class TestPostgresCatalog : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase();
    void cleanupTestCase();
    void cleanup();

    void factoryValidatesWithoutConnecting();
    void listsSpatialLayers();

private:
    bool execOn(QSqlDatabase &db, const QString &sql, QString *error);
    QString createFixture(const QString &suffix, QString *error);
    bool requireAvailable();

    QString mBaseUri;
    QString mAdminConnection;
    bool mAvailable = false;
    int mCounter = 0;
    QStringList mSchemas;
};

bool TestPostgresCatalog::execOn(QSqlDatabase &db, const QString &sql, QString *error)
{
    QSqlQuery query(db);
    if (query.exec(sql))
        return true;
    if (error) {
        *error = QStringLiteral("%1: %2").arg(sql, query.lastError().text());
    }
    return false;
}

void TestPostgresCatalog::initTestCase()
{
    mBaseUri = qEnvironmentVariable("OSM_TEST_PG_URI");
    if (mBaseUri.isEmpty()) {
        qInfo() << "OSM_TEST_PG_URI 未设置，跳过 PostgreSQL 目录集成测试";
        return;
    }
    if (!QSqlDatabase::isDriverAvailable(QStringLiteral("QPSQL"))) {
        qWarning() << "QPSQL 驱动不可用，跳过 PostgreSQL 目录集成测试";
        return;
    }

    const QUrl url(mBaseUri);
    mAdminConnection = QStringLiteral("osm_wb_pg_catalog_test_%1")
                           .arg(QCoreApplication::applicationPid());
    bool opened = false;
    QString connectionError;
    {
        QSqlDatabase db = QSqlDatabase::addDatabase(QStringLiteral("QPSQL"), mAdminConnection);
        db.setHostName(url.host());
        db.setPort(url.port(5432));
        QString databaseName = url.path();
        if (databaseName.startsWith(QLatin1Char('/')))
            databaseName.remove(0, 1);
        db.setDatabaseName(databaseName);
        QString userName = url.userName(QUrl::FullyDecoded);
        if (userName.isNull())
            userName = url.userName();
        QString password = url.password(QUrl::FullyDecoded);
        if (password.isNull())
            password = url.password();
        db.setUserName(userName);
        db.setPassword(password);
        opened = db.open();
        if (!opened)
            connectionError = db.lastError().text();
    }
    if (!opened) {
        QSqlDatabase::removeDatabase(mAdminConnection);
        mAdminConnection.clear();
        qWarning() << "无法连接 PostgreSQL，跳过集成测试:" << connectionError;
        return;
    }

    {
        QSqlDatabase db = QSqlDatabase::database(mAdminConnection, false);
        QSqlQuery query(db);
        if (!query.exec(QStringLiteral("SELECT postgis_version()"))) {
            qWarning() << "数据库未安装 PostGIS，跳过集成测试:" << query.lastError().text();
        } else {
            mAvailable = true;
        }
    }

    if (!mAvailable) {
        {
            QSqlDatabase db = QSqlDatabase::database(mAdminConnection, false);
            db.close();
        }
        QSqlDatabase::removeDatabase(mAdminConnection);
        mAdminConnection.clear();
    }
}

void TestPostgresCatalog::cleanupTestCase()
{
    if (!mAdminConnection.isEmpty()) {
        {
            QSqlDatabase db = QSqlDatabase::database(mAdminConnection, false);
            for (const QString &schema : std::as_const(mSchemas)) {
                QSqlQuery query(db);
                query.exec(QStringLiteral("DROP SCHEMA IF EXISTS %1 CASCADE")
                               .arg(quoteIdentifier(schema)));
            }
            db.close();
        }
        QSqlDatabase::removeDatabase(mAdminConnection);
    }
}

void TestPostgresCatalog::cleanup()
{
    if (mAvailable && !mAdminConnection.isEmpty()) {
        QSqlDatabase db = QSqlDatabase::database(mAdminConnection, false);
        for (const QString &schema : std::as_const(mSchemas)) {
            QSqlQuery query(db);
            query.exec(QStringLiteral("DROP SCHEMA IF EXISTS %1 CASCADE")
                           .arg(quoteIdentifier(schema)));
        }
    }
    mSchemas.clear();
}

bool TestPostgresCatalog::requireAvailable()
{
    if (mAvailable)
        return true;
    QTest::qSkip("OSM_TEST_PG_URI/QPSQL/PostGIS 不可用，跳过 PostgreSQL 目录集成测试",
                 __FILE__, __LINE__);
    return false;
}

QString TestPostgresCatalog::createFixture(const QString &suffix, QString *error)
{
    if (!requireAvailable())
        return QString();

    const QString schema = QStringLiteral("osm_wb_%1_%2_%3")
                               .arg(QCoreApplication::applicationPid())
                               .arg(++mCounter)
                               .arg(suffix);
    QSqlDatabase db = QSqlDatabase::database(mAdminConnection, false);
    if (!execOn(db, QStringLiteral("CREATE SCHEMA %1").arg(quoteIdentifier(schema)), error))
        return QString();
    mSchemas.append(schema);

    const QString q = quoteIdentifier(schema);
    if (!execOn(db, QStringLiteral(
                    "CREATE TABLE %1.roads ("
                    " id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,"
                    " name text, geom geometry(LineString, 4326))").arg(q), error)
        || !execOn(db, QStringLiteral(
                    "CREATE TABLE %1.custom ("
                    " code integer NOT NULL,"
                    " label text, geom geometry(Point, 3857))").arg(q), error)
        || !execOn(db, QStringLiteral(
                    // 索引名不能写成 %1_code_uq：%1 已经是带引号的标识符，
                    // 拼出来会得到 "schema"_code_uq 这种非法名字。
                    "CREATE UNIQUE INDEX ON %1.custom (code)").arg(q), error)
        || !execOn(db, QStringLiteral(
                    "CREATE TABLE %1.nokey ("
                    " name text PRIMARY KEY, geom geometry(Point, 4326))").arg(q), error)
        || !execOn(db, QStringLiteral(
                    "CREATE TABLE %1.plain ("
                    " id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY, value text)")
                       .arg(q), error)) {
        return QString();
    }
    return schema;
}

void TestPostgresCatalog::factoryValidatesWithoutConnecting()
{
    QString error;
    const auto invalid = PostgresDataProvider::createCatalog(
        DataSourceURI(QStringLiteral("postgresql://alice:secret@localhost:5432/")), &error);
    QVERIFY(!invalid);
    QVERIFY(error.contains(QStringLiteral("数据库")));
    QVERIFY(!error.contains(QStringLiteral("secret")));

    error.clear();
    const auto catalog = PostgresDataProvider::createCatalog(
        DataSourceURI(QStringLiteral("postgresql://alice:secret@localhost:5432/gis")), &error);
    QVERIFY2(catalog, qPrintable(error));
    QVERIFY(error.isEmpty());
}

void TestPostgresCatalog::listsSpatialLayers()
{
    if (!requireAvailable())
        return;

    QString error;
    const QString schema = createFixture(QStringLiteral("catalog"), &error);
    QVERIFY2(!schema.isEmpty(), qPrintable(error));

    const auto catalog = PostgresDataProvider::createCatalog(
        DataSourceURI(mBaseUri), &error);
    QVERIFY2(catalog, qPrintable(error));

    QVector<DataProviderLayerInfo> allLayers;
    QVERIFY2(catalog->listLayers(&allLayers, &error), qPrintable(error));

    QVector<DataProviderLayerInfo> ours;
    for (const DataProviderLayerInfo &layer : std::as_const(allLayers)) {
        QVERIFY(layer.schema != QStringLiteral("pg_catalog"));
        QVERIFY(layer.schema != QStringLiteral("information_schema"));
        QVERIFY(!layer.schema.startsWith(QStringLiteral("pg_")));
        if (layer.schema == schema)
            ours.append(layer);
    }
    // 目录列出库里全部用户表：三张空间表 + plain（属性表）。
    // 属性表只是不能当图层用，仍然要能被浏览和右键建表/执行 SQL。
    QCOMPARE(ours.size(), 4);

    QHash<QString, DataProviderLayerInfo> byTable;
    for (const DataProviderLayerInfo &layer : std::as_const(ours))
        byTable.insert(layer.name, layer);
    QVERIFY(byTable.contains(QStringLiteral("roads")));
    QVERIFY(byTable.contains(QStringLiteral("custom")));
    QVERIFY(byTable.contains(QStringLiteral("nokey")));
    QVERIFY(byTable.contains(QStringLiteral("plain")));

    const DataProviderLayerInfo plain = byTable.value(QStringLiteral("plain"));
    QVERIFY(!plain.spatial);
    QVERIFY(plain.geometryColumn.isEmpty());

    const DataProviderLayerInfo roads = byTable.value(QStringLiteral("roads"));
    QCOMPARE(roads.geometryColumn, QStringLiteral("geom"));
    QCOMPARE(roads.keyColumn, QStringLiteral("id"));
    QCOMPARE(roads.wkbType, WkbType::LineString);
    QCOMPARE(roads.crs.authId(), QStringLiteral("EPSG:4326"));
    QVERIFY(roads.issue.isEmpty());

    const DataProviderLayerInfo custom = byTable.value(QStringLiteral("custom"));
    QCOMPARE(custom.geometryColumn, QStringLiteral("geom"));
    QCOMPARE(custom.keyColumn, QStringLiteral("code"));
    QCOMPARE(custom.wkbType, WkbType::Point);
    QCOMPARE(custom.crs.authId(), QStringLiteral("EPSG:3857"));
    QVERIFY(custom.issue.isEmpty());

    const DataProviderLayerInfo nokey = byTable.value(QStringLiteral("nokey"));
    QVERIFY(nokey.keyColumn.isEmpty());
    QVERIFY(!nokey.issue.isEmpty());
    QCOMPARE(nokey.wkbType, WkbType::Point);
    QCOMPARE(nokey.crs.authId(), QStringLiteral("EPSG:4326"));
}

QTEST_GUILESS_MAIN(TestPostgresCatalog)

#include "tst_postgrescatalog.moc"
