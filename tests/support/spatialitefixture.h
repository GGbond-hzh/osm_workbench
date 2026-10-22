#pragma once

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QString>
#include <QStringList>
#include <QtGlobal>

#include <sqlite3.h>

namespace test_support {

inline QString sqliteError(sqlite3 *db, const QString &context)
{
    return QStringLiteral("%1: %2")
        .arg(context, QString::fromUtf8(db ? sqlite3_errmsg(db) : "sqlite3 句柄为空"));
}

inline bool execSqlite(sqlite3 *db, const QString &sql, QString *error = nullptr)
{
    char *message = nullptr;
    const int rc = sqlite3_exec(db, sql.toUtf8().constData(), nullptr, nullptr, &message);
    if (rc == SQLITE_OK) {
        sqlite3_free(message);
        if (error)
            error->clear();
        return true;
    }
    if (error) {
        *error = QStringLiteral("%1（%2）")
                     .arg(QString::fromUtf8(message ? message : sqlite3_errmsg(db)), sql);
    }
    sqlite3_free(message);
    return false;
}

inline QString spatialiteLocation()
{
    const QString explicitPath = qEnvironmentVariable("OSM_TEST_SPATIALITE");
    if (!explicitPath.isEmpty())
        return explicitPath;

    QString location = qEnvironmentVariable("OSM_SPATIALITE_ROOT");
    if (location.isEmpty())
        return QStringLiteral("mod_spatialite");   // 走 PATH（测试 CMake 已注入）

    const QFileInfo info(location);
    if (info.isDir())
        return QDir(location).filePath(QStringLiteral("mod_spatialite"));
    return location;
}

inline bool loadSpatialite(sqlite3 *db, QString *error)
{
    const QString location = spatialiteLocation();
    if (location.isEmpty()) {
        if (error)
            *error = QStringLiteral("未找到 mod_spatialite（可设置 OSM_TEST_SPATIALITE 或 OSM_SPATIALITE_ROOT）");
        return false;
    }

    sqlite3_enable_load_extension(db, 1);
    const QByteArray encoded = location.toUtf8();
    int rc = sqlite3_load_extension(db, encoded.constData(),
                                    "sqlite3_modspatialite_init", nullptr);
    if (rc != SQLITE_OK)
        rc = sqlite3_load_extension(db, encoded.constData(), nullptr, nullptr);
    sqlite3_enable_load_extension(db, 0);
    if (rc != SQLITE_OK) {
        if (error)
            *error = sqliteError(db, QStringLiteral("加载 SpatiaLite 扩展失败"));
        return false;
    }

    if (!execSqlite(db, QStringLiteral("PRAGMA trusted_schema=ON"), error))
        return false;

    sqlite3_stmt *stmt = nullptr;
    rc = sqlite3_prepare_v2(db, "SELECT spatialite_version()", -1, &stmt, nullptr);
    if (rc != SQLITE_OK || !stmt) {
        if (error)
            *error = sqliteError(db, QStringLiteral("调用 spatialite_version() 失败"));
        sqlite3_finalize(stmt);
        return false;
    }
    const bool ok = sqlite3_step(stmt) == SQLITE_ROW;
    if (!ok && error)
        *error = sqliteError(db, QStringLiteral("spatialite_version() 未返回结果"));
    sqlite3_finalize(stmt);
    return ok;
}

inline bool probeSpatialite(QString *error = nullptr)
{
    if (spatialiteLocation().isEmpty()) {
        if (error)
            *error = QStringLiteral("未找到 mod_spatialite（可设置 OSM_TEST_SPATIALITE 或 OSM_SPATIALITE_ROOT）");
        return false;
    }

    sqlite3 *db = nullptr;
    if (sqlite3_open(":memory:", &db) != SQLITE_OK) {
        if (error)
            *error = sqliteError(db, QStringLiteral("打开内存数据库失败"));
        sqlite3_close(db);
        return false;
    }
    const bool ok = loadSpatialite(db, error);
    sqlite3_close(db);
    return ok;
}

inline bool createSpatialiteFixture(const QString &path, QString *error = nullptr)
{
    sqlite3 *db = nullptr;
    const int rc = sqlite3_open(QFile::encodeName(path).constData(), &db);
    if (rc != SQLITE_OK) {
        if (error)
            *error = sqliteError(db, QStringLiteral("创建测试数据库失败"));
        sqlite3_close(db);
        return false;
    }

    bool ok = false;
    do {
        if (!loadSpatialite(db, error))
            break;
        if (!execSqlite(db, QStringLiteral("SELECT InitSpatialMetadata(1)"), error))
            break;
        if (!execSqlite(db, QStringLiteral(
                "CREATE TABLE roads ("
                " fid INTEGER PRIMARY KEY AUTOINCREMENT, name TEXT, lanes INTEGER, built DATETIME);"
                "SELECT AddGeometryColumn('roads', 'geom', 4326, 'LINESTRING', 'XY');"
                "CREATE TABLE parcels ("
                " parcel_id INTEGER PRIMARY KEY AUTOINCREMENT, label TEXT);"
                "SELECT AddGeometryColumn('parcels', 'shape', 3857, 'POLYGON', 'XY');"
                "CREATE TABLE nokey (code TEXT PRIMARY KEY, label TEXT);"
                "SELECT AddGeometryColumn('nokey', 'geom', 4326, 'POINT', 'XY');"
                "CREATE TABLE plain (id INTEGER PRIMARY KEY AUTOINCREMENT, value TEXT);"),
            error)) {
            break;
        }
        ok = true;
    } while (false);

    sqlite3_close(db);
    return ok;
}

} // namespace test_support
