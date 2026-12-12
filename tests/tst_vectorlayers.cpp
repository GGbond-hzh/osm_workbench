// ============================================================================
// tst_vectorlayers.cpp —— 数据库表 → MapScene 的转换测试
//
// 覆盖：
//   · 坐标系白名单（4326/4490 直通，3857/900913 反算，其余拒绝）
//   · 几何类型白名单
//   · unsupportedTableReason：属性表 / 无 SRID / 不支持的坐标系给出可读原因
//   · WKB 解码：点、线、面、EWKB 的 SRID 头、ISO 的 Z 偏移、截断载荷
//   · buildVectorLayer 端到端：真读一张 SpatiaLite 表，校验要素数与范围
// 依赖：SQLite + 运行期可用的 mod_spatialite；缺失时相关用例 QSKIP。
// ============================================================================

#include "databasetable.h"
#include "vectorlayers.h"
#include "io/format/spatialexport.h"
#include "io/format/spatialstore.h"
#include "io/parser/osmparser.h"
#include "io/provider/DataProviderRegistry.h"

#include "support/spatialitefixture.h"

#include <QFile>
#include <QTemporaryDir>
#include <QtTest>

#include <cmath>
#include <cstring>
#include <memory>

using namespace app;
using namespace core;

namespace {

/** 测试允许用全局注册表：测试目标只链接一份 osm_core，不存在插件那种分裂。 */
const DataProviderRegistry &testRegistry()
{
    return DataProviderRegistry::instance();
}

void appendU32(QByteArray &out, quint32 value)
{
    for (int i = 0; i < 4; ++i)
        out.append(char((value >> (8 * i)) & 0xFFu));
}

void appendDouble(QByteArray &out, double value)
{
    quint64 bits = 0;
    std::memcpy(&bits, &value, sizeof(double));
    for (int i = 0; i < 8; ++i)
        out.append(char((bits >> (8 * i)) & 0xFFu));
}

QByteArray wkbPoint(double x, double y, bool ewkb = false, quint32 srid = 0)
{
    QByteArray out;
    out.append(char(1));   // little endian
    quint32 type = 1u;
    if (ewkb)
        type |= 0x20000000u;   // EWKB SRID 标志
    appendU32(out, type);
    if (ewkb)
        appendU32(out, srid);
    appendDouble(out, x);
    appendDouble(out, y);
    return out;
}

QByteArray wkbLineString(const QVector<QPointF> &points)
{
    QByteArray out;
    out.append(char(1));
    appendU32(out, 2u);
    appendU32(out, quint32(points.size()));
    for (const QPointF &point : points) {
        appendDouble(out, point.x());
        appendDouble(out, point.y());
    }
    return out;
}

/** 一个外环（闭合）的多边形。 */
QByteArray wkbPolygon(const QVector<QPointF> &ring)
{
    QByteArray out;
    out.append(char(1));
    appendU32(out, 3u);
    appendU32(out, 1u);              // 环数
    appendU32(out, quint32(ring.size()));
    for (const QPointF &point : ring) {
        appendDouble(out, point.x());
        appendDouble(out, point.y());
    }
    return out;
}

DatabaseTable pointTable(const QString &path)
{
    DatabaseTable table;
    table.providerKey = QStringLiteral("sqlite");
    table.path = path;
    table.name = QStringLiteral("poi");
    table.geometryColumn = QStringLiteral("geom");
    table.keyColumn = QStringLiteral("fid");
    table.spatial = true;
    table.wkbTypeName = QStringLiteral("Point");
    table.crsAuthId = QStringLiteral("EPSG:4326");
    return table;
}

} // namespace

class TestVectorLayers : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase();
    void spatialRoundTrip();
    void sqliteDuplicateIdentityPreservesExistingFile();
    void spatialTail();
    void projectedExportAndRollback();
    void crsWhitelist();
    void geometryTypeWhitelist();
    void rejectsUnsupportedTables();
    void decodesPointAndEwkb();
    void decodesLineString();
    void decodesPolygon();
    void appliesTransform();
    void rejectsTruncatedWkb();
    void buildsLayerFromSpatialite();
    void buildsLayerFromWebMercator();

private:
    QTemporaryDir mTempDir;
    QString mSpatialitePath;   // 含 4326 点表 poi
    QString mMercatorPath;     // 含 3857 面表 zones
    QString mProbeError;
    bool mSpatialite = false;
};

void TestVectorLayers::initTestCase()
{
    QVERIFY(mTempDir.isValid());
    mSpatialite = test_support::probeSpatialite(&mProbeError);
    if (!mSpatialite)
        return;   // 集成用例逐个 QSKIP；纯函数用例不依赖数据库

    const auto build = [this](const QString &name, const QString &sql, QString *path) {
        *path = mTempDir.filePath(name);
        QFile::remove(*path);
        sqlite3 *db = nullptr;
        if (sqlite3_open(QFile::encodeName(*path).constData(), &db) != SQLITE_OK) {
            sqlite3_close(db);
            return false;
        }
        QString error;
        bool ok = test_support::loadSpatialite(db, &error)
               && test_support::execSqlite(db, QStringLiteral("SELECT InitSpatialMetadata(1)"), &error)
               && test_support::execSqlite(db, sql, &error);
        sqlite3_close(db);
        if (!ok)
            qWarning("%s", qPrintable(error));
        return ok;
    };

    mSpatialitePath = mTempDir.filePath(QStringLiteral("vector.sqlite"));
    QVERIFY(build(QStringLiteral("vector.sqlite"),
                  QStringLiteral("CREATE TABLE poi (fid INTEGER PRIMARY KEY AUTOINCREMENT, name TEXT);"
                                 "SELECT AddGeometryColumn('poi', 'geom', 4326, 'POINT', 'XY');"
                                 "INSERT INTO poi (name, geom) VALUES "
                                 "('a', GeomFromText('POINT(8 47)', 4326)),"
                                 "('b', GeomFromText('POINT(9 48)', 4326)),"
                                 "('c', GeomFromText('POINT(10 49)', 4326));"),
                  &mSpatialitePath));

    mMercatorPath = mTempDir.filePath(QStringLiteral("mercator.sqlite"));
    const QString mercatorSql = QStringLiteral(
        "CREATE TABLE zones (fid INTEGER PRIMARY KEY AUTOINCREMENT, name TEXT);"
        "SELECT AddGeometryColumn('zones', 'geom', 3857, 'POLYGON', 'XY');"
        "INSERT INTO zones (name, geom) VALUES ('z', GeomFromText('POLYGON(("
        "890555 1113255, 1000000 1113255, 1000000 1200000, 890555 1200000, 890555 1113255))', 3857));");
    QString ignored;
    QVERIFY(build(QStringLiteral("mercator.sqlite"), mercatorSql, &ignored));
}

void TestVectorLayers::crsWhitelist()
{
    QVERIFY(isSupportedCrs(CoordinateReferenceSystem::fromAuthId(QStringLiteral("EPSG:4326"))));
    QVERIFY(isSupportedCrs(CoordinateReferenceSystem::fromAuthId(QStringLiteral("EPSG:4490"))));
    QVERIFY(isSupportedCrs(CoordinateReferenceSystem::fromAuthId(QStringLiteral("EPSG:3857"))));
    QVERIFY(isSupportedCrs(CoordinateReferenceSystem::fromAuthId(QStringLiteral("EPSG:900913"))));
    // CGCS2000 的三度带投影需要 PROJ，明确拒绝
    QVERIFY(!isSupportedCrs(CoordinateReferenceSystem::fromAuthId(QStringLiteral("EPSG:4547"))));
    QVERIFY(!isSupportedCrs(CoordinateReferenceSystem()));

    QVERIFY(isGeographicCrs(CoordinateReferenceSystem::fromAuthId(QStringLiteral("EPSG:4326"))));
    QVERIFY(!isGeographicCrs(CoordinateReferenceSystem::fromAuthId(QStringLiteral("EPSG:3857"))));
    QVERIFY(!supportedCrsList().isEmpty());
}

void TestVectorLayers::geometryTypeWhitelist()
{
    QVERIFY(isSupportedGeometryType(WkbType::Point));
    QVERIFY(isSupportedGeometryType(WkbType::LineString));
    QVERIFY(isSupportedGeometryType(WkbType::Polygon));
    QVERIFY(isSupportedGeometryType(WkbType::MultiPolygon));
    QVERIFY(isSupportedGeometryType(WkbType::GeometryCollection));
    QVERIFY(!isSupportedGeometryType(WkbType::Unknown));
}

void TestVectorLayers::rejectsUnsupportedTables()
{
    // 属性表：不能作为图层
    DatabaseTable table = pointTable(QStringLiteral("/tmp/x.sqlite"));
    table.spatial = false;
    const QString plain = unsupportedTableReason(table);
    QVERIFY(!plain.isEmpty());
    QVERIFY(plain.contains(QStringLiteral("属性表")));

    // 目录已经诊断出问题：原样透传
    table = pointTable(QStringLiteral("/tmp/x.sqlite"));
    table.issue = QStringLiteral("没有整数主键");
    QCOMPARE(unsupportedTableReason(table), QStringLiteral("没有整数主键"));

    // 没有 SRID
    table = pointTable(QStringLiteral("/tmp/x.sqlite"));
    table.crsAuthId.clear();
    QVERIFY(unsupportedTableReason(table).contains(QStringLiteral("SRID")));

    // 坐标系不在白名单
    table = pointTable(QStringLiteral("/tmp/x.sqlite"));
    table.crsAuthId = QStringLiteral("EPSG:4547");
    const QString crs = unsupportedTableReason(table);
    QVERIFY(crs.contains(QStringLiteral("EPSG:4547")));
    QVERIFY(crs.contains(QStringLiteral("暂不支持")));

    // 完全合法的表：空串
    QVERIFY(unsupportedTableReason(pointTable(QStringLiteral("/tmp/x.sqlite"))).isEmpty());
}

void TestVectorLayers::decodesPointAndEwkb()
{
    WkbDecodeResult result;
    QString error;
    QVERIFY2(decodeWkbGeometry(wkbPoint(8.5, 47.25), &result, &error), qPrintable(error));
    QCOMPARE(result.points.size(), 1);
    QCOMPARE(result.points.first(), QPointF(8.5, 47.25));
    QVERIFY(result.boundsValid);
    QCOMPARE(result.bounds(), QRectF(QPointF(8.5, 47.25), QPointF(8.5, 47.25)));
    QVERIFY(!result.hasArea);
    QVERIFY(!result.hasLine);

    // EWKB：带 SRID 头，坐标不变
    result = WkbDecodeResult{};
    QVERIFY2(decodeWkbGeometry(wkbPoint(1.0, 2.0, true, 4326), &result, &error), qPrintable(error));
    QCOMPARE(result.points.size(), 1);
    QCOMPARE(result.points.first(), QPointF(1.0, 2.0));

    // ISO 的 Z 变体（1001）：附加坐标被跳过
    result = WkbDecodeResult{};
    QByteArray zPoint;
    zPoint.append(char(1));
    appendU32(zPoint, 1001u);
    appendDouble(zPoint, 3.0);
    appendDouble(zPoint, 4.0);
    appendDouble(zPoint, 5.0);
    QVERIFY2(decodeWkbGeometry(zPoint, &result, &error), qPrintable(error));
    QCOMPARE(result.points.first(), QPointF(3.0, 4.0));
}

void TestVectorLayers::decodesLineString()
{
    WkbDecodeResult result;
    QString error;
    const QVector<QPointF> points{QPointF(0, 0), QPointF(1, 1), QPointF(2, 0)};
    QVERIFY2(decodeWkbGeometry(wkbLineString(points), &result, &error), qPrintable(error));
    QVERIFY(result.hasLine);
    QVERIFY(!result.hasArea);
    QCOMPARE(result.lines.elementCount(), 3);
    QCOMPARE(result.bounds(), QRectF(QPointF(0, 0), QPointF(2, 1)));
}

void TestVectorLayers::decodesPolygon()
{
    WkbDecodeResult result;
    QString error;
    const QVector<QPointF> ring{QPointF(0, 0), QPointF(2, 0), QPointF(2, 2),
                                QPointF(0, 2), QPointF(0, 0)};
    QVERIFY2(decodeWkbGeometry(wkbPolygon(ring), &result, &error), qPrintable(error));
    QVERIFY(result.hasArea);
    QCOMPARE(result.areas.elementCount(), 5);
    QCOMPARE(result.bounds(), QRectF(QPointF(0, 0), QPointF(2, 2)));
    QVERIFY(result.areas.contains(QPointF(1, 1)));
    QVERIFY(!result.areas.contains(QPointF(5, 5)));
}

void TestVectorLayers::appliesTransform()
{
    WkbDecodeResult result;
    QString error;
    // Web 墨卡托 → 经纬度的粗略换算由调用方提供；这里只验证转换被逐点应用
    const auto transform = [](QPointF point) { return QPointF(point.x() * 2.0, point.y() * 3.0); };
    QVERIFY(decodeWkbGeometry(wkbLineString({QPointF(1, 1), QPointF(2, 2)}),
                              &result, &error, transform));
    QCOMPARE(result.bounds(), QRectF(QPointF(2, 3), QPointF(4, 6)));
}

void TestVectorLayers::rejectsTruncatedWkb()
{
    WkbDecodeResult result;
    QString error;
    const QByteArray full = wkbLineString({QPointF(0, 0), QPointF(1, 1)});
    QVERIFY(!decodeWkbGeometry(full.left(full.size() - 4), &result, &error));
    QVERIFY(!error.isEmpty());

    // 空载荷不报错，但也没有任何几何
    result = WkbDecodeResult{};
    error.clear();
    QVERIFY(decodeWkbGeometry(QByteArray(), &result, &error));
    QVERIFY(result.points.isEmpty());
    QVERIFY(!result.boundsValid);
    QVERIFY(result.bounds().isNull());
}

void TestVectorLayers::buildsLayerFromSpatialite()
{
    if (!mSpatialite)
        QSKIP(qPrintable(mProbeError));

    const auto result = buildVectorLayer(pointTable(mSpatialitePath), testRegistry());
    QVERIFY2(result.ok(), qPrintable(result.error));
    QCOMPARE(result.importedCount, qint64(3));
    QCOMPARE(result.skippedCount, qint64(0));
    QCOMPARE(result.geometryTypeName, QStringLiteral("Point"));
    QCOMPARE(result.crsAuthId, QStringLiteral("EPSG:4326"));
    QCOMPARE(result.layerId, pointTable(mSpatialitePath).layerId());

    QVERIFY(result.scene != nullptr);
    QCOMPARE(result.scene->points.size(), 3);
    QVERIFY(result.scene->densePoints);
    QVERIFY(result.scene->bounds.valid);
    QCOMPARE(result.scene->bounds.minLon, 8.0);
    QCOMPARE(result.scene->bounds.maxLon, 10.0);
    QCOMPARE(result.scene->bounds.minLat, 47.0);
    QCOMPARE(result.scene->bounds.maxLat, 49.0);

    // 不可导入的表在进入 provider 之前就被拦下
    DatabaseTable plain = pointTable(mSpatialitePath);
    plain.spatial = false;
    const auto rejected = buildVectorLayer(plain, testRegistry());
    QVERIFY(!rejected.ok());
    QVERIFY(rejected.error.contains(QStringLiteral("属性表")));
}

void TestVectorLayers::buildsLayerFromWebMercator()
{
    if (!mSpatialite)
        QSKIP(qPrintable(mProbeError));

    DatabaseTable table;
    table.providerKey = QStringLiteral("sqlite");
    table.path = mMercatorPath;
    table.name = QStringLiteral("zones");
    table.geometryColumn = QStringLiteral("geom");
    table.keyColumn = QStringLiteral("fid");
    table.spatial = true;
    table.wkbTypeName = QStringLiteral("Polygon");
    table.crsAuthId = QStringLiteral("EPSG:3857");

    const auto result = buildVectorLayer(table, testRegistry());
    QVERIFY2(result.ok(), qPrintable(result.error));
    QCOMPARE(result.importedCount, qint64(1));
    QVERIFY(result.scene != nullptr);
    QCOMPARE(result.scene->features.size(), 1);
    QCOMPARE(result.scene->features.first().layer, 2);   // 面
    QVERIFY(result.scene->features.first().area);

    // 3857 的 890555 m 约等于 8°E；关键回归点是「没有被当成十进制度直通」
    QVERIFY(result.scene->bounds.valid);
    QVERIFY(result.scene->bounds.minLon < 90.0);
    QVERIFY(std::abs(result.scene->bounds.minLon - 8.0) < 0.05);
    QVERIFY(result.scene->bounds.minLat > 9.0);
    QVERIFY(result.scene->bounds.minLat < 11.0);
}

void TestVectorLayers::spatialRoundTrip()
{
    const bool postgres = qEnvironmentVariableIsSet("G1_TEST_PG_SCHEMA");
    if (!postgres && !mSpatialite) QSKIP(qPrintable(mProbeError));
    const auto input = QFINDTESTDATA("data/spatial-roundtrip.osm");
    QFile source(input);
    QVERIFY(source.open(QIODevice::ReadOnly));
    auto parser = osm::OsmParser::createForPath(input);
    osm::OsmData data;
    QString error;
    QVERIFY2(parser->parse(source, data, &error), qPrintable(error));
    auto table = pointTable(mTempDir.filePath("roundtrip.sqlite"));
    osm::io::SpatialTarget target;
    target.kind = osm::io::SpatialTarget::Spatialite;
    target.path = table.path;
    if (postgres) {
        target.kind = osm::io::SpatialTarget::Postgis;
        table.providerKey = "postgresql";
        table.host = target.host = qEnvironmentVariable("PGHOST");
        table.port = target.port = qEnvironmentVariableIntValue("PGPORT");
        table.userName = target.user = qEnvironmentVariable("PGUSER");
        table.password = target.password = qEnvironmentVariable("PGPASSWORD");
        table.database = target.database = qEnvironmentVariable("PGDATABASE");
        table.schema = target.schema = qEnvironmentVariable("G1_TEST_PG_SCHEMA");
    }
    std::atomic_bool cancel{false};
    try {
        osm::io::SpatialExport writer(target, &cancel);
        writer.addLayer("first", data);
        writer.addLayer("second", data);
        writer.finish();
        QCOMPARE(writer.counts().points, postgres ? 26 : 2);
        QCOMPARE(writer.counts().lines, 6);
        QCOMPARE(writer.counts().areas, 2);
    } catch (const std::exception &e) { QFAIL(e.what()); }
    if (!postgres) {
        sqlite3 *raw = nullptr;
        const int opened = sqlite3_open_v2(table.path.toUtf8().constData(), &raw, SQLITE_OPEN_READONLY, nullptr);
        std::unique_ptr<sqlite3, decltype(&sqlite3_close)> db(raw, sqlite3_close);
        QCOMPARE(opened, SQLITE_OK);
        const auto count = [&](const char *sql) -> qint64 {
            sqlite3_stmt *rawStmt = nullptr;
            const int prepared = sqlite3_prepare_v2(db.get(), sql, -1, &rawStmt, nullptr);
            std::unique_ptr<sqlite3_stmt, decltype(&sqlite3_finalize)> stmt(rawStmt, sqlite3_finalize);
            return prepared == SQLITE_OK && sqlite3_step(stmt.get()) == SQLITE_ROW
                       ? sqlite3_column_int64(stmt.get(), 0) : -1;
        };
        QCOMPARE(count("SELECT COUNT(*) FROM node_coordinates"), 26);
        QCOMPARE(count("SELECT COUNT(*) FROM points WHERE osm_id=1"), 0);
        QCOMPARE(count("SELECT COUNT(*) FROM idx_points_geom"), 2);
        QCOMPARE(count("SELECT COUNT(DISTINCT n.source_id) FROM resolved_way_nodes w "
                       "JOIN node_coordinates n ON n.object_key=w.node_key AND n.source_id=w.source_id "
                       "WHERE n.osm_id=1 AND n.longitude_wgs84=114.0 AND n.latitude_wgs84=30.0"), 2);
        QCOMPARE(count("SELECT COUNT(*) FROM resolved_way_nodes WHERE node_id=999 AND node_key IS NULL"), 2);
    }
    const QStringList names{"points", "lines", "areas"};
    const QStringList types{"Point","LineString","MultiPolygon"};
    const QStringList labels{"新站名","测试路","双院馆"};
    const QStringList keys{"geom","surface","addr:housenumber"};
    const QStringList values{"几何标签","asphalt","七号"};
    for (int i = 0; i < names.size(); ++i) {
        table.name = names[i]; table.wkbTypeName = types[i];
        const auto read = buildVectorLayer(table, testRegistry());
        QVERIFY2(read.scene, qPrintable(read.error));
        bool matched = false;
        for (const auto &label : read.scene->labels) matched |= label.text == labels[i];
        QVERIFY2(matched, qPrintable(names[i] + " label missing"));
        bool found = false;
        for (int j = 0; j < (i ? read.scene->features.size() : read.scene->points.size()); ++j) {
            MapSelection selection{table.name, read.scene, i, j};
            for (const auto &t : selection.tags()) found |= t.key == keys[i] && t.value == values[i];
        }
        QVERIFY2(found, qPrintable(names[i] + " selected field missing"));
        if (i == 2) {
            const auto &path = read.scene->features.first().path;
            QVERIFY(path.contains(QPointF(114.005,30.005)));
            QVERIFY(!path.contains(QPointF(114.015,30.015)));
            QVERIFY(path.contains(QPointF(114.07,30.01)));
        }
    }
}

void TestVectorLayers::sqliteDuplicateIdentityPreservesExistingFile()
{
    if (!mSpatialite) QSKIP(qPrintable(mProbeError));
    osm::io::SpatialTarget target;
    target.kind = osm::io::SpatialTarget::Spatialite;
    target.path = mTempDir.filePath("duplicate-identity.sqlite");
    const QByteArray previousOutput = "existing output";
    QFile output(target.path);
    QVERIFY(output.open(QIODevice::WriteOnly));
    QCOMPARE(output.write(previousOutput), previousOutput.size());
    output.close();

    {
        auto store = osm::io::openSpatialStore(target, nullptr);
        store->row("sources", {1, QStringLiteral("test"), QStringLiteral("EPSG:4326")});
        store->row("objects", {1, 1, QStringLiteral("node"), 7, QVariant(), 114.0, 30.0});
        store->row("objects", {2, 1, QStringLiteral("node"), 7, QVariant(), 114.0, 30.0});
        QVERIFY_EXCEPTION_THROWN(store->finish({}), std::runtime_error);
    }

    QVERIFY(output.open(QIODevice::ReadOnly));
    QCOMPARE(output.readAll(), previousOutput);
}

void TestVectorLayers::projectedExportAndRollback()
{
    auto table = pointTable(mTempDir.filePath("projected.sqlite"));
    table.name = "points";
    table.crsAuthId = "EPSG:3857";
    osm::io::SpatialTarget target;
    target.kind = osm::io::SpatialTarget::Spatialite;
    target.path = table.path; target.srid = 3857;
    const bool pg = qEnvironmentVariableIsSet("G1_TEST_PG_SCHEMA");
    if (pg) {
        table.providerKey = "postgresql"; target.kind = osm::io::SpatialTarget::Postgis;
        table.host = target.host = qEnvironmentVariable("PGHOST"); table.port = target.port = qEnvironmentVariableIntValue("PGPORT");
        table.userName = target.user = qEnvironmentVariable("PGUSER"); table.password = target.password = qEnvironmentVariable("PGPASSWORD");
        table.database = target.database = qEnvironmentVariable("PGDATABASE");
        table.schema = target.schema = qEnvironmentVariable("G1_TEST_PG_SCHEMA") + "_crs";
    } else if (!mSpatialite) QSKIP(qPrintable(mProbeError));
    osm::OsmData data;
    osm::Node node; node.id=7; node.lon=12690421.95043319; node.lat=3503549.8435043753;
    node.tags.append(osm::Tag{"name","控制点"}); data.addNode(node);
    std::atomic_bool cancel{false};
    auto write = [&](bool abort) {
        osm::io::SpatialExport writer(target,&cancel);
        writer.addLayer("control",data,"EPSG:3857");
        cancel.store(abort);
        writer.finish();
    };
    try {
        if (pg) {
            QVERIFY_EXCEPTION_THROWN(write(true), std::runtime_error);
            cancel.store(false);
        }
        write(false);
        if (pg) { QVERIFY_EXCEPTION_THROWN(write(false), std::runtime_error); }
        else { QVERIFY_EXCEPTION_THROWN(write(true), std::runtime_error); }
    } catch (const std::exception &e) { QFAIL(e.what()); }
    const auto result=buildVectorLayer(table, testRegistry());
    QVERIFY2(result.scene,qPrintable(result.error));
    QCOMPARE(result.scene->points.size(),1);
    QVERIFY(std::abs(result.scene->points[0].x()-114) < 0.000001);
    QVERIFY(std::abs(result.scene->points[0].y()-30) < 0.000001);
}

void TestVectorLayers::spatialTail()
{
    const auto path = qEnvironmentVariable("G1_TEST_TAIL_SQLITE");
    const auto schema = qEnvironmentVariable("G1_TEST_TAIL_SCHEMA");
    if (path.isEmpty() && schema.isEmpty()) QSKIP("optional large fixture");
    auto table = pointTable(path);
    table.name = "points";
    if (!schema.isEmpty()) {
        table.providerKey = "postgresql"; table.schema = schema;
        table.host = qEnvironmentVariable("PGHOST"); table.port = qEnvironmentVariableIntValue("PGPORT");
        table.userName = qEnvironmentVariable("PGUSER"); table.password = qEnvironmentVariable("PGPASSWORD");
        table.database = qEnvironmentVariable("PGDATABASE");
    }
    const auto read = buildVectorLayer(table, testRegistry());
    QVERIFY2(read.scene, qPrintable(read.error));
    QVERIFY(read.importedCount > 500000);
    const int end = read.scene->points.size()-1;
    const auto p = read.scene->points[end];
    QVERIFY(read.scene->queryPoints(QRectF(p-QPointF(.001,.001), QSizeF(.002,.002))).contains(end));
    const MapSelection selection{table.name,read.scene,0,end};
    bool found = false;
    for (const auto &t : selection.tags()) found |= t.key == "name" && t.value == "尾部控制点";
    QVERIFY(found);
}

QTEST_GUILESS_MAIN(TestVectorLayers)

#include "tst_vectorlayers.moc"
