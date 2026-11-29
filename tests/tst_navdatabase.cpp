// ============================================================================
// tst_navdatabase.cpp —— 导航数据库表结构与 SQLite 导出测试
// 所属：tests（链接 osm_core + Qt6::Sql）
//
// 覆盖：SQLite 建表、路网等级/方向、道路点序列、双向邻接边、POI 和名称索引。
// PostgreSQL 集成仅在设置 OSM_TEST_PG_URI 时执行，避免普通测试依赖外部库。
// ============================================================================

#include "io/format/navdatabase.h"
#include "io/format/navdata.h"

#include <QSqlDatabase>
#include <QSqlError>
#include <QSqlQuery>
#include <QTemporaryDir>
#include <QUrl>
#include <QFile>
#include <QtTest>

#include <limits>

using namespace osm::nav;

namespace {

NavDataset makeData()
{
    NavDataset data;
    data.info.version = 1;
    data.info.crsEpsg = 4326;
    data.info.createdAtMs = 1700000000000;
    data.info.sourceFile = QStringLiteral("nav-db-test.osm");
    data.info.generator = QStringLiteral("tst_navdatabase");

    NavRoad road;
    road.sourceWayId = 100;
    road.name = QStringLiteral("测试道路");
    road.ref = QStringLiteral("G100");
    road.highway = QStringLiteral("primary");
    road.roadClass = NavRoadClass::Primary;
    road.direction = NavRoadDirection::TwoWay;
    road.speedLimitKph = 50;
    road.points = {
        {1, 114.00, 30.00},
        {2, 114.01, 30.01},
        {3, 114.02, 30.02},
    };
    data.roads.append(road);

    NavPoi poi;
    poi.sourceNodeId = 10;
    poi.name = QStringLiteral("测试咖啡");
    poi.category = NavPoiCategory::Amenity;
    poi.categoryValue = QStringLiteral("cafe");
    poi.address = QStringLiteral("测试路 1 号");
    poi.lon = 114.03;
    poi.lat = 30.03;
    data.pois.append(poi);
    return data;
}

quint64 scalar(QSqlDatabase &db, const QString &sql, QString *error = nullptr)
{
    QSqlQuery query(db);
    if (!query.exec(sql) || !query.next()) {
        if (error)
            *error = query.lastError().text();
        return std::numeric_limits<quint64>::max();
    }
    return query.value(0).toULongLong();
}

} // namespace

class TstNavDatabase : public QObject
{
    Q_OBJECT
private slots:
    void sqliteSchemaAndTopology();
    void sqliteCancellationCleansTarget();
    void postgresImportWhenConfigured();
};

void TstNavDatabase::sqliteSchemaAndTopology()
{
    if (!QSqlDatabase::isDriverAvailable(QStringLiteral("QSQLITE")))
        QSKIP("QSQLITE 驱动不可用");
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString path = dir.filePath(QStringLiteral("nav.sqlite"));
    NavDatabaseReport report;
    QString error;
    QVERIFY2(exportNavToSqlite(makeData(), path, &report, &error), qPrintable(error));
    QCOMPARE(report.roads, qint64(1));
    QCOMPARE(report.roadPoints, qint64(3));
    QCOMPARE(report.adjacencyEdges, qint64(4));
    QCOMPARE(report.pois, qint64(1));
    QCOMPARE(report.nodes, qint64(3));
    QCOMPARE(report.nameRefs, qint64(3));

    const QString connection = QStringLiteral("tst_navdatabase_sqlite");
    {
        QSqlDatabase db = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), connection);
        db.setDatabaseName(path);
        QVERIFY2(db.open(), qPrintable(db.lastError().text()));
        QCOMPARE(scalar(db, QStringLiteral("SELECT COUNT(*) FROM nav_roads")), quint64(1));
        QCOMPARE(scalar(db, QStringLiteral("SELECT COUNT(*) FROM nav_road_points")), quint64(3));
        QCOMPARE(scalar(db, QStringLiteral("SELECT COUNT(*) FROM nav_road_adjacency")), quint64(4));
        QCOMPARE(scalar(db, QStringLiteral("SELECT COUNT(*) FROM nav_pois")), quint64(1));
        QCOMPARE(scalar(db, QStringLiteral("SELECT COUNT(*) FROM nav_nodes")), quint64(3));
        QCOMPARE(scalar(db, QStringLiteral("SELECT road_class FROM nav_roads WHERE road_id=100")),
                 quint64(NavRoadClass::Primary));
        QCOMPARE(scalar(db, QStringLiteral("SELECT COUNT(*) FROM nav_road_adjacency "
                                               "WHERE from_node_id=1 AND to_node_id=2")), quint64(1));
        QCOMPARE(scalar(db, QStringLiteral("SELECT COUNT(*) FROM nav_road_adjacency "
                                               "WHERE from_node_id=2 AND to_node_id=1")), quint64(1));
        db.close();
    }
    QSqlDatabase::removeDatabase(connection);
}

void TstNavDatabase::sqliteCancellationCleansTarget()
{
    if (!QSqlDatabase::isDriverAvailable(QStringLiteral("QSQLITE")))
        QSKIP("QSQLITE 驱动不可用");
    QTemporaryDir dir;
    const QString path = dir.filePath(QStringLiteral("cancelled.sqlite"));
    std::atomic_bool cancel{true};
    QString error;
    QVERIFY(!exportNavToSqlite(makeData(), path, nullptr, &error, {}, &cancel));
    QVERIFY(!QFile::exists(path));
}

void TstNavDatabase::postgresImportWhenConfigured()
{
    const QString uriText = qEnvironmentVariable("OSM_TEST_PG_URI");
    if (uriText.isEmpty() || !QSqlDatabase::isDriverAvailable(QStringLiteral("QPSQL")))
        QSKIP("未设置 OSM_TEST_PG_URI 或 QPSQL 驱动不可用");
    const QUrl uri(uriText);
    PostgresImportOptions options;
    options.host = uri.host();
    options.port = uri.port(5432);
    options.database = uri.path().mid(1);
    options.userName = uri.userName();
    options.password = uri.password();
    options.schema = QStringLiteral("osmnav_test");
    NavDatabaseReport report;
    QString error;
    QVERIFY2(importNavToPostgres(makeData(), options, &report, &error), qPrintable(error));
    QCOMPARE(report.roads, qint64(1));
    QCOMPARE(report.pois, qint64(1));
}

QTEST_APPLESS_MAIN(TstNavDatabase)
#include "tst_navdatabase.moc"
