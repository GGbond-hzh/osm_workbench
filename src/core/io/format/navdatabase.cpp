// ============================================================================
// io/format/navdatabase.cpp —— NavDataset 数据库落盘实现
// 所属：src/core/io/format（osm_core 静态库）
// 说明：SQLite 与 PostgreSQL 共用相同的表结构和写入步骤，仅建表语法、冲突
//       语法和连接方式不同。路网按道路点顺序生成 direction 对应的有向邻接边。
// ============================================================================

#include "io/format/navdatabase.h"
#include "io/format/navformat.h"
#include "io/provider/SqlSession.h"

#include <QFile>
#include <QDir>
#include <QFileInfo>
#include <QHash>
#include <QSaveFile>
#include <QSet>
#include <QSqlDatabase>
#include <QSqlError>
#include <QSqlQuery>
#include <QTemporaryFile>

#include <algorithm>
#include <atomic>
#include <limits>

namespace osm::nav {

namespace {

std::atomic<quint64> connectionCounter{0};

bool fail(QString *error, const QString &message)
{
    if (error)
        *error = message;
    return false;
}

bool cancelled(std::atomic_bool *cancel)
{
    return cancel && cancel->load(std::memory_order_relaxed);
}

QString quoteIdentifier(const QString &identifier)
{
    QString escaped = identifier;
    escaped.replace(QLatin1Char('"'), QStringLiteral("\"\""));
    return QLatin1Char('"') + escaped + QLatin1Char('"');
}

bool validSchema(const QString &schema)
{
    if (schema.isEmpty() || schema.size() > 63 || schema.front().isDigit())
        return false;
    for (const QChar ch : schema) {
        if (!(ch.isLetterOrNumber() || ch == QLatin1Char('_')))
            return false;
    }
    return true;
}

bool exec(QSqlDatabase &db, const QString &sql, QString *error)
{
    QSqlQuery query(db);
    if (query.exec(sql))
        return true;
    return fail(error, QStringLiteral("执行数据库语句失败：%1\nSQL: %2")
                           .arg(query.lastError().text(), sql.left(500)));
}

bool execScript(QSqlDatabase &db, const QString &script, QString *error)
{
    for (const QString &sql : core::splitSqlStatements(script)) {
        if (!exec(db, sql, error))
            return false;
    }
    return true;
}

bool begin(QSqlDatabase &db, QString *error)
{
    if (db.transaction())
        return true;
    return fail(error, QStringLiteral("无法开始数据库事务：%1").arg(db.lastError().text()));
}

bool commit(QSqlDatabase &db, QString *error)
{
    if (db.commit())
        return true;
    db.rollback();
    return fail(error, QStringLiteral("提交数据库事务失败：%1").arg(db.lastError().text()));
}

bool prepare(QSqlQuery &query, const QString &sql, QString *error)
{
    if (query.prepare(sql))
        return true;
    return fail(error, QStringLiteral("预编译数据库语句失败：%1\nSQL: %2")
                           .arg(query.lastError().text(), sql.left(500)));
}

bool execPrepared(QSqlQuery &query, QString *error)
{
    if (query.exec())
        return true;
    return fail(error, QStringLiteral("写入数据库失败：%1").arg(query.lastError().text()));
}

QString table(const QString &schemaPrefix, const QString &name)
{
    return schemaPrefix + name;
}

QString sqliteDdl()
{
    return QStringLiteral(
        "CREATE TABLE nav_metadata ("
        "  key TEXT PRIMARY KEY, value TEXT NOT NULL"
        ");"
        "CREATE TABLE nav_roads ("
        "  road_id INTEGER PRIMARY KEY,"
        "  name TEXT, ref TEXT, highway TEXT NOT NULL,"
        "  road_class INTEGER NOT NULL, direction INTEGER NOT NULL,"
        "  speed_limit_kph INTEGER NOT NULL, flags INTEGER NOT NULL,"
        "  timestamp_ms INTEGER NOT NULL,"
        "  start_node_id INTEGER NOT NULL, end_node_id INTEGER NOT NULL,"
        "  point_count INTEGER NOT NULL"
        ");"
        "CREATE TABLE nav_road_points ("
        "  road_id INTEGER NOT NULL, seq INTEGER NOT NULL,"
        "  node_id INTEGER NOT NULL, lon REAL NOT NULL, lat REAL NOT NULL,"
        "  PRIMARY KEY (road_id, seq)"
        ");"
        "CREATE TABLE nav_road_adjacency ("
        "  road_id INTEGER NOT NULL, seq INTEGER NOT NULL,"
        "  from_node_id INTEGER NOT NULL, to_node_id INTEGER NOT NULL,"
        "  direction INTEGER NOT NULL,"
        "  PRIMARY KEY (road_id, seq, from_node_id, to_node_id)"
        ");"
        "CREATE TABLE nav_nodes ("
        "  node_id INTEGER PRIMARY KEY, lon REAL NOT NULL, lat REAL NOT NULL"
        ");"
        "CREATE TABLE nav_pois ("
        "  poi_id INTEGER PRIMARY KEY, name TEXT, category INTEGER NOT NULL,"
        "  category_value TEXT, address TEXT, lon REAL NOT NULL, lat REAL NOT NULL,"
        "  timestamp_ms INTEGER NOT NULL"
        ");"
        "CREATE TABLE nav_name_index ("
        "  name_norm TEXT NOT NULL, element_kind INTEGER NOT NULL,"
        "  source_id INTEGER NOT NULL,"
        "  PRIMARY KEY (name_norm, element_kind, source_id)"
        ");"
        "PRAGMA user_version=1;");
}

QString postgresDdl(const QString &schemaPrefix)
{
    return QStringLiteral(
        "CREATE TABLE IF NOT EXISTS %1nav_metadata ("
        "  key text PRIMARY KEY, value text NOT NULL"
        ");"
        "CREATE TABLE IF NOT EXISTS %1nav_roads ("
        "  road_id bigint PRIMARY KEY,"
        "  name text, ref text, highway text NOT NULL,"
        "  road_class smallint NOT NULL, direction smallint NOT NULL,"
        "  speed_limit_kph smallint NOT NULL, flags smallint NOT NULL,"
        "  timestamp_ms bigint NOT NULL,"
        "  start_node_id bigint NOT NULL, end_node_id bigint NOT NULL,"
        "  point_count integer NOT NULL"
        ");"
        "CREATE TABLE IF NOT EXISTS %1nav_road_points ("
        "  road_id bigint NOT NULL, seq integer NOT NULL,"
        "  node_id bigint NOT NULL, lon double precision NOT NULL,"
        "  lat double precision NOT NULL, PRIMARY KEY (road_id, seq)"
        ");"
        "CREATE TABLE IF NOT EXISTS %1nav_road_adjacency ("
        "  road_id bigint NOT NULL, seq integer NOT NULL,"
        "  from_node_id bigint NOT NULL, to_node_id bigint NOT NULL,"
        "  direction smallint NOT NULL,"
        "  PRIMARY KEY (road_id, seq, from_node_id, to_node_id)"
        ");"
        "CREATE TABLE IF NOT EXISTS %1nav_nodes ("
        "  node_id bigint PRIMARY KEY, lon double precision NOT NULL,"
        "  lat double precision NOT NULL"
        ");"
        "CREATE TABLE IF NOT EXISTS %1nav_pois ("
        "  poi_id bigint PRIMARY KEY, name text, category smallint NOT NULL,"
        "  category_value text, address text, lon double precision NOT NULL,"
        "  lat double precision NOT NULL, timestamp_ms bigint NOT NULL"
        ");"
        "CREATE TABLE IF NOT EXISTS %1nav_name_index ("
        "  name_norm text NOT NULL, element_kind smallint NOT NULL,"
        "  source_id bigint NOT NULL,"
        "  PRIMARY KEY (name_norm, element_kind, source_id)"
        ");")
        .arg(schemaPrefix);
}

bool createIndexes(QSqlDatabase &db, const QString &p, QString *error)
{
    const QStringList statements{
        QStringLiteral("CREATE INDEX IF NOT EXISTS idx_nav_road_points_node ON %1nav_road_points(node_id)").arg(p),
        QStringLiteral("CREATE INDEX IF NOT EXISTS idx_nav_adj_from ON %1nav_road_adjacency(from_node_id)").arg(p),
        QStringLiteral("CREATE INDEX IF NOT EXISTS idx_nav_adj_to ON %1nav_road_adjacency(to_node_id)").arg(p),
        QStringLiteral("CREATE INDEX IF NOT EXISTS idx_nav_pois_category ON %1nav_pois(category)").arg(p),
        QStringLiteral("CREATE INDEX IF NOT EXISTS idx_nav_pois_lonlat ON %1nav_pois(lon, lat)").arg(p),
        QStringLiteral("CREATE INDEX IF NOT EXISTS idx_nav_name_source ON %1nav_name_index(element_kind, source_id)").arg(p),
    };
    for (const QString &sql : statements) {
        if (!exec(db, sql, error))
            return false;
    }
    return true;
}

bool insertMetadata(QSqlDatabase &db, const QString &p, const NavDataset &data, QString *error)
{
    QSqlQuery query(db);
    if (!prepare(query, QStringLiteral(
            "INSERT INTO %1nav_metadata(key, value) VALUES(?, ?) "
            "ON CONFLICT(key) DO UPDATE SET value=excluded.value").arg(p), error))
        return false;
    const QVector<QPair<QString, QString>> entries{
        {QStringLiteral("format"), QStringLiteral("osmnav-sql")},
        {QStringLiteral("format_version"), QStringLiteral("1")},
        {QStringLiteral("file_version"), QString::number(data.info.version)},
        {QStringLiteral("crs"), QStringLiteral("EPSG:%1").arg(data.info.crsEpsg)},
        {QStringLiteral("axis_order"), QStringLiteral("lon,lat")},
        {QStringLiteral("source_file"), data.info.sourceFile},
        {QStringLiteral("generator"), data.info.generator},
        {QStringLiteral("created_at_ms"), QString::number(data.info.createdAtMs)},
    };
    for (const auto &entry : entries) {
        query.bindValue(0, entry.first);
        query.bindValue(1, entry.second);
        if (!execPrepared(query, error))
            return false;
    }
    for (auto it = data.info.metadata.cbegin(); it != data.info.metadata.cend(); ++it) {
        query.bindValue(0, it.key());
        query.bindValue(1, it.value());
        if (!execPrepared(query, error))
            return false;
    }
    return true;
}

void appendDirectionalEdges(const NavRoad &road, QVector<QPair<qint64, qint64>> *edges)
{
    for (qsizetype i = 1; i < road.points.size(); ++i) {
        const qint64 a = road.points.at(i - 1).nodeId;
        const qint64 b = road.points.at(i).nodeId;
        if (road.direction == NavRoadDirection::TwoWay) {
            edges->append({a, b});
            edges->append({b, a});
        } else if (road.direction == NavRoadDirection::Forward) {
            edges->append({a, b});
        } else {
            edges->append({b, a});
        }
    }
}

bool populate(QSqlDatabase &db, const NavDataset &data, bool postgres, const QString &p,
              NavDatabaseReport *report, QString *error,
              std::function<void(double)> progress, std::atomic_bool *cancel)
{
    QSqlQuery roadQuery(db);
    QSqlQuery pointQuery(db);
    QSqlQuery adjacencyQuery(db);
    QSqlQuery poiQuery(db);
    QSqlQuery nameQuery(db);
    if (!prepare(roadQuery, QStringLiteral(
                     "INSERT INTO %1nav_roads(road_id,name,ref,highway,road_class,direction,"
                     "speed_limit_kph,flags,timestamp_ms,start_node_id,end_node_id,point_count) "
                     "VALUES(?,?,?,?,?,?,?,?,?,?,?,?)").arg(p), error)
        || !prepare(pointQuery, QStringLiteral(
                     "INSERT INTO %1nav_road_points(road_id,seq,node_id,lon,lat) VALUES(?,?,?,?,?)").arg(p), error)
        || !prepare(adjacencyQuery, QStringLiteral(
                     "INSERT INTO %1nav_road_adjacency(road_id,seq,from_node_id,to_node_id,direction) "
                     "VALUES(?,?,?,?,?)").arg(p), error)
        || !prepare(poiQuery, QStringLiteral(
                     "INSERT INTO %1nav_pois(poi_id,name,category,category_value,address,lon,lat,timestamp_ms) "
                     "VALUES(?,?,?,?,?,?,?,?)").arg(p), error)
        || !prepare(nameQuery, QStringLiteral(
                     "INSERT INTO %1nav_name_index(name_norm,element_kind,source_id) VALUES(?,?,?)%2")
                         .arg(p, postgres ? QStringLiteral(" ON CONFLICT DO NOTHING") : QStringLiteral(" ON CONFLICT DO NOTHING")), error)) {
        return false;
    }

    NavDatabaseReport local;
    const qint64 total = qint64(data.roads.size()) + qint64(data.pois.size());
    qint64 done = 0;
    const auto step = [&]() -> bool {
        ++done;
        if (cancelled(cancel))
            return false;
        if (progress && total > 0)
            progress(double(done) / double(total));
        return true;
    };

    for (const NavRoad &road : data.roads) {
        roadQuery.bindValue(0, road.sourceWayId);
        roadQuery.bindValue(1, road.name);
        roadQuery.bindValue(2, road.ref);
        roadQuery.bindValue(3, road.highway);
        roadQuery.bindValue(4, int(road.roadClass));
        roadQuery.bindValue(5, int(road.direction));
        roadQuery.bindValue(6, int(road.speedLimitKph));
        roadQuery.bindValue(7, int(road.flags));
        roadQuery.bindValue(8, road.timestampMs);
        roadQuery.bindValue(9, road.startNodeId());
        roadQuery.bindValue(10, road.endNodeId());
        roadQuery.bindValue(11, int(road.points.size()));
        if (!execPrepared(roadQuery, error))
            return false;
        ++local.roads;

        for (qsizetype i = 0; i < road.points.size(); ++i) {
            const NavPoint &point = road.points.at(i);
            pointQuery.bindValue(0, road.sourceWayId);
            pointQuery.bindValue(1, int(i));
            pointQuery.bindValue(2, point.nodeId);
            pointQuery.bindValue(3, point.lon);
            pointQuery.bindValue(4, point.lat);
            if (!execPrepared(pointQuery, error))
                return false;
            ++local.roadPoints;
        }

        QVector<QPair<qint64, qint64>> edges;
        appendDirectionalEdges(road, &edges);
        for (qsizetype i = 0; i < edges.size(); ++i) {
            adjacencyQuery.bindValue(0, road.sourceWayId);
            adjacencyQuery.bindValue(1, int(i));
            adjacencyQuery.bindValue(2, edges.at(i).first);
            adjacencyQuery.bindValue(3, edges.at(i).second);
            adjacencyQuery.bindValue(4, int(road.direction));
            if (!execPrepared(adjacencyQuery, error))
                return false;
            ++local.adjacencyEdges;
        }

        const QString normalized = normalizeNavName(road.name);
        if (!normalized.isEmpty()) {
            nameQuery.bindValue(0, normalized);
            nameQuery.bindValue(1, int(NavElementKind::Road));
            nameQuery.bindValue(2, road.sourceWayId);
            if (!execPrepared(nameQuery, error))
                return false;
            local.nameRefs += std::max(0, nameQuery.numRowsAffected());
        }
        const QString normalizedRef = normalizeNavName(road.ref);
        if (!normalizedRef.isEmpty() && normalizedRef != normalized) {
            nameQuery.bindValue(0, normalizedRef);
            nameQuery.bindValue(1, int(NavElementKind::Road));
            nameQuery.bindValue(2, road.sourceWayId);
            if (!execPrepared(nameQuery, error))
                return false;
            local.nameRefs += std::max(0, nameQuery.numRowsAffected());
        }
        if (!step())
            return fail(error, QStringLiteral("数据库写入已取消"));
    }

    for (const NavPoi &poi : data.pois) {
        poiQuery.bindValue(0, poi.sourceNodeId);
        poiQuery.bindValue(1, poi.name);
        poiQuery.bindValue(2, int(poi.category));
        poiQuery.bindValue(3, poi.categoryValue);
        poiQuery.bindValue(4, poi.address);
        poiQuery.bindValue(5, poi.lon);
        poiQuery.bindValue(6, poi.lat);
        poiQuery.bindValue(7, poi.timestampMs);
        if (!execPrepared(poiQuery, error))
            return false;
        ++local.pois;
        const QString normalized = normalizeNavName(poi.name);
        if (!normalized.isEmpty()) {
            nameQuery.bindValue(0, normalized);
            nameQuery.bindValue(1, int(NavElementKind::Poi));
            nameQuery.bindValue(2, poi.sourceNodeId);
            if (!execPrepared(nameQuery, error))
                return false;
            local.nameRefs += std::max(0, nameQuery.numRowsAffected());
        }
        if (!step())
            return fail(error, QStringLiteral("数据库写入已取消"));
    }

    const QString nodesSql = postgres
        ? QStringLiteral("INSERT INTO %1nav_nodes(node_id,lon,lat) "
                         "SELECT node_id, MIN(lon), MIN(lat) FROM %1nav_road_points "
                         "GROUP BY node_id ON CONFLICT (node_id) DO NOTHING").arg(p)
        : QStringLiteral("INSERT INTO nav_nodes(node_id,lon,lat) "
                         "SELECT node_id, MIN(lon), MIN(lat) FROM nav_road_points "
                         "GROUP BY node_id");
    if (!exec(db, nodesSql, error))
        return false;
    {
        QSqlQuery count(db);
        if (!count.exec(QStringLiteral("SELECT COUNT(*) FROM %1nav_nodes").arg(p)) || !count.next())
            return fail(error, QStringLiteral("统计导航节点失败：%1").arg(count.lastError().text()));
        local.nodes = count.value(0).toLongLong();
    }
    if (!createIndexes(db, p, error))
        return false;
    if (report)
        *report = local;
    return true;
}

bool prepareDatabase(QSqlDatabase &db, bool postgres, const QString &schemaPrefix,
                     QString *error)
{
    if (!begin(db, error))
        return false;
    if (postgres) {
        const QStringList drops{
            QStringLiteral("DROP TABLE IF EXISTS %1nav_road_adjacency CASCADE").arg(schemaPrefix),
            QStringLiteral("DROP TABLE IF EXISTS %1nav_road_points CASCADE").arg(schemaPrefix),
            QStringLiteral("DROP TABLE IF EXISTS %1nav_roads CASCADE").arg(schemaPrefix),
            QStringLiteral("DROP TABLE IF EXISTS %1nav_pois CASCADE").arg(schemaPrefix),
            QStringLiteral("DROP TABLE IF EXISTS %1nav_nodes CASCADE").arg(schemaPrefix),
            QStringLiteral("DROP TABLE IF EXISTS %1nav_name_index CASCADE").arg(schemaPrefix),
            QStringLiteral("DROP TABLE IF EXISTS %1nav_metadata CASCADE").arg(schemaPrefix),
        };
        for (const QString &sql : drops) {
            if (!exec(db, sql, error))
                return false;
        }
        return execScript(db, postgresDdl(schemaPrefix), error);
    }
    return execScript(db, sqliteDdl(), error);
}

} // namespace

bool exportNavToSqlite(const NavDataset &data, const QString &path,
                       NavDatabaseReport *report, QString *error,
                       std::function<void(double)> progress,
                       std::atomic_bool *cancel)
{
    if (error)
        error->clear();
    if (path.trimmed().isEmpty())
        return fail(error, QStringLiteral("SQLite 输出路径为空"));
    if (!QSqlDatabase::isDriverAvailable(QStringLiteral("QSQLITE")))
        return fail(error, QStringLiteral("QSQLITE 驱动不可用，请检查 Qt 的 sqldrivers 插件"));
    const QFileInfo outputInfo(path);
    if (!outputInfo.dir().exists())
        return fail(error, QStringLiteral("SQLite 输出目录不存在：%1").arg(outputInfo.absolutePath()));

    QTemporaryFile temp(outputInfo.dir().filePath(QStringLiteral(".osmnav-XXXXXX.sqlite")));
    temp.setAutoRemove(false);
    if (!temp.open())
        return fail(error, QStringLiteral("无法创建 SQLite 临时文件：%1").arg(temp.errorString()));
    const QString tempPath = temp.fileName();
    temp.close();

    const QString connectionName = QStringLiteral("nav_sqlite_export_%1")
                                       .arg(connectionCounter.fetch_add(1));
    bool ok = false;
    NavDatabaseReport localReport;
    {
        QSqlDatabase db = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), connectionName);
        db.setDatabaseName(tempPath);
        db.setConnectOptions(QStringLiteral("QSQLITE_BUSY_TIMEOUT=5000"));
        if (!db.open()) {
            fail(error, QStringLiteral("无法打开 SQLite：%1").arg(db.lastError().text()));
        } else {
            if (exec(db, QStringLiteral("PRAGMA foreign_keys=ON"), error)
                && exec(db, QStringLiteral("PRAGMA journal_mode=OFF"), error)
                && exec(db, QStringLiteral("PRAGMA synchronous=OFF"), error)
                && prepareDatabase(db, false, {}, error)
                && populate(db, data, false, {}, &localReport, error, progress, cancel)
                && commit(db, error)) {
                ok = true;
            } else {
                db.rollback();
            }
            db.close();
        }
    }
    QSqlDatabase::removeDatabase(connectionName);

    if (ok) {
        QFile tempFile(tempPath);
        QSaveFile destination(path);
        if (!tempFile.open(QIODevice::ReadOnly)
            || !destination.open(QIODevice::WriteOnly)) {
            ok = fail(error, QStringLiteral("无法原子写入 SQLite 文件：%1").arg(path));
        } else {
            QByteArray buffer(256 * 1024, Qt::Uninitialized);
            while (!tempFile.atEnd()) {
                const qint64 read = tempFile.read(buffer.data(), buffer.size());
                if (read < 0 || destination.write(buffer.constData(), read) != read) {
                    ok = fail(error, QStringLiteral("复制 SQLite 数据失败"));
                    break;
                }
            }
            if (ok && !destination.commit())
                ok = fail(error, QStringLiteral("保存 SQLite 文件失败：%1")
                                       .arg(destination.errorString()));
        }
        if (ok)
            QFile::remove(tempPath);
    }
    if (QFile::exists(tempPath))
        QFile::remove(tempPath);
    if (ok) {
        if (report)
            *report = localReport;
        if (progress)
            progress(1.0);
    }
    return ok;
}

bool importNavToPostgres(const NavDataset &data, const PostgresImportOptions &options,
                         NavDatabaseReport *report, QString *error,
                         std::function<void(double)> progress,
                         std::atomic_bool *cancel)
{
    if (error)
        error->clear();
    if (!validSchema(options.schema))
        return fail(error, QStringLiteral("PostgreSQL schema 名称无效：%1").arg(options.schema));
    if (options.database.trimmed().isEmpty() || options.userName.trimmed().isEmpty())
        return fail(error, QStringLiteral("PostgreSQL 数据库名和用户名不能为空"));
    if (!QSqlDatabase::isDriverAvailable(QStringLiteral("QPSQL")))
        return fail(error, QStringLiteral(
            "QPSQL 驱动不可用：请确认 Qt 的 sqldrivers/qsqlpsql 插件与 libpq 在 PATH 中"
            "（可设置 OSM_PG_ROOT）"));

    const QString connectionName = QStringLiteral("nav_postgres_import_%1")
                                       .arg(connectionCounter.fetch_add(1));
    NavDatabaseReport localReport;
    bool ok = false;
    {
        QSqlDatabase db = QSqlDatabase::addDatabase(QStringLiteral("QPSQL"), connectionName);
        db.setHostName(options.host);
        db.setPort(options.port);
        db.setDatabaseName(options.database);
        db.setUserName(options.userName);
        db.setPassword(options.password);
        db.setConnectOptions(QStringLiteral("connect_timeout=5"));
        if (!db.open()) {
            fail(error, QStringLiteral("无法连接 PostgreSQL %1:%2/%3：%4")
                           .arg(options.host).arg(options.port).arg(options.database,
                                                                    db.lastError().text()));
        } else {
            const QString schemaPrefix = quoteIdentifier(options.schema) + QLatin1Char('.');
            if (!exec(db, QStringLiteral("CREATE SCHEMA IF NOT EXISTS %1")
                              .arg(quoteIdentifier(options.schema)), error)
                || !prepareDatabase(db, true, schemaPrefix, error)
                || !insertMetadata(db, schemaPrefix, data, error)
                || !populate(db, data, true, schemaPrefix, &localReport, error, progress, cancel)
                || !commit(db, error)) {
                db.rollback();
            } else {
                ok = true;
            }
            db.close();
        }
    }
    QSqlDatabase::removeDatabase(connectionName);
    if (ok) {
        if (report)
            *report = localReport;
        if (progress)
            progress(1.0);
    }
    return ok;
}

} // namespace osm::nav
