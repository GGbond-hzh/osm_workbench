// ============================================================================
// core/io/provider/SqliteDataProvider.cpp —— SQLite / SpatiaLite 实现
// 说明见 SqliteDataProvider.h。要点：
//   - 扩展加载失败、元数据不完整（无 layer / 无空间列 / 无整数主键）都拒绝打开；
//   - 所有标识符双引号转义；属性值统一经 Fields::convertValue 归一；
//   - 批量写用 SAVEPOINT 包一层，天然支持嵌套在显式事务内；
//   - 读取转换失败时迭代器置错并停止（不静默丢数据）。
// ============================================================================

#include "io/provider/SqliteDataProvider.h"

#include "io/provider/DataProviderCatalog.h"
#include "io/provider/DataSourceURI.h"

#include <sqlite3.h>

#include <QtCore/qdatetime.h>
#include <QtCore/qdir.h>
#include <QtCore/qfileinfo.h>
#include <QtCore/qset.h>
#include <QtCore/qstringlist.h>

#include <limits>
#include <utility>

namespace core {

namespace {

const char *const kSavepoint = "osm_wb_write";

QString quoteIdentifier(const QString &name)
{
    QString escaped = name;
    escaped.replace(QLatin1Char('"'), QStringLiteral("\"\""));
    return QLatin1Char('"') + escaped + QLatin1Char('"');
}

QString sqliteMessage(sqlite3 *db, const QString &context)
{
    return QStringLiteral("%1: %2").arg(context, QString::fromUtf8(sqlite3_errmsg(db)));
}

bool execSql(sqlite3 *db, const QString &sql, QString *error)
{
    char *rawError = nullptr;
    const int rc = sqlite3_exec(db, sql.toUtf8().constData(), nullptr, nullptr, &rawError);
    if (rc == SQLITE_OK) {
        sqlite3_free(rawError);
        return true;
    }
    const QString detail = rawError ? QString::fromUtf8(rawError)
                                    : QString::fromUtf8(sqlite3_errmsg(db));
    sqlite3_free(rawError);
    if (error)
        *error = QStringLiteral("执行 SQL 失败: %1").arg(detail);
    return false;
}

bool prepareSql(sqlite3 *db, const QString &sql, sqlite3_stmt **stmt, QString *error)
{
    *stmt = nullptr;
    const int rc = sqlite3_prepare_v2(db, sql.toUtf8().constData(), -1, stmt, nullptr);
    if (rc != SQLITE_OK) {
        if (error)
            *error = sqliteMessage(db, QStringLiteral("准备 SQL 失败"));
        return false;
    }
    return true;
}

/** 局部语句守卫：离开作用域自动 finalize。 */
class Statement
{
public:
    explicit Statement(sqlite3_stmt *stmt = nullptr) : mStmt(stmt) {}
    ~Statement() { sqlite3_finalize(mStmt); }
    Statement(const Statement &) = delete;
    Statement &operator=(const Statement &) = delete;

    sqlite3_stmt *get() const { return mStmt; }
    sqlite3_stmt **out() { return &mStmt; }
    /** 提前释放语句（幂等）；用于在 RELEASE SAVEPOINT 前腾出游标。 */
    void reset()
    {
        sqlite3_finalize(mStmt);
        mStmt = nullptr;
    }

private:
    sqlite3_stmt *mStmt = nullptr;
};

FieldType fieldTypeFromDeclared(const QString &declared)
{
    const QString t = declared.toUpper();
    if (t.contains(QLatin1String("BOOL")))
        return FieldType::Bool;
    if (t.contains(QLatin1String("DATETIME")) || t.contains(QLatin1String("TIMESTAMP")))
        return FieldType::DateTime;
    if (t.contains(QLatin1String("DATE")))
        return FieldType::Date;
    if (t.contains(QLatin1String("TIME")))
        return FieldType::Time;
    if (t.contains(QLatin1String("INT")))
        return FieldType::Int64;
    if (t.contains(QLatin1String("REAL")) || t.contains(QLatin1String("FLOA"))
        || t.contains(QLatin1String("DOUB")) || t.contains(QLatin1String("NUMERIC"))
        || t.contains(QLatin1String("DECIMAL")))
        return FieldType::Double;
    if (t.contains(QLatin1String("BLOB")) || t.contains(QLatin1String("BINARY")))
        return FieldType::Blob;
    return FieldType::String;
}

WkbType wkbTypeFromSqliteValue(sqlite3_stmt *stmt, int column)
{
    const int type = sqlite3_column_type(stmt, column);
    if (type == SQLITE_INTEGER || type == SQLITE_FLOAT) {
        int code = sqlite3_column_int(stmt, column);
        if (code >= 1000)
            code %= 1000;   // OGC Z/M/ZM 编码退化为基础类型
        return wkbTypeFromOgcCode(code);
    }
    if (type == SQLITE_TEXT) {
        const QString name = QString::fromUtf8(
            reinterpret_cast<const char *>(sqlite3_column_text(stmt, column)),
            sqlite3_column_bytes(stmt, column));
        bool ok = false;
        const WkbType result = wkbTypeFromName(name, &ok);
        return ok ? result : WkbType::Unknown;
    }
    return WkbType::Unknown;
}

QVariant columnValue(sqlite3_stmt *stmt, int column, FieldType type)
{
    if (sqlite3_column_type(stmt, column) == SQLITE_NULL)
        return QVariant();

    switch (type) {
    case FieldType::Bool: {
        if (sqlite3_column_type(stmt, column) == SQLITE_TEXT) {
            const QString text = QString::fromUtf8(
                reinterpret_cast<const char *>(sqlite3_column_text(stmt, column)),
                sqlite3_column_bytes(stmt, column)).trimmed();
            const bool truthy = !text.isEmpty() && text.compare(QLatin1String("0"), Qt::CaseInsensitive) != 0
                             && text.compare(QLatin1String("false"), Qt::CaseInsensitive) != 0;
            return QVariant(truthy);
        }
        return QVariant(sqlite3_column_int64(stmt, column) != 0);
    }
    case FieldType::Int32:
    case FieldType::Int64:
        return QVariant(qlonglong(sqlite3_column_int64(stmt, column)));
    case FieldType::Double:
        return QVariant(sqlite3_column_double(stmt, column));
    case FieldType::Date: {
        const QString text = QString::fromUtf8(
            reinterpret_cast<const char *>(sqlite3_column_text(stmt, column)),
            sqlite3_column_bytes(stmt, column)).trimmed();
        QDate date = QDate::fromString(text, Qt::ISODate);
        if (!date.isValid())
            date = QDateTime::fromString(text, Qt::ISODate).date();
        return date.isValid() ? QVariant(date) : QVariant(text);
    }
    case FieldType::DateTime: {
        const QString text = QString::fromUtf8(
            reinterpret_cast<const char *>(sqlite3_column_text(stmt, column)),
            sqlite3_column_bytes(stmt, column)).trimmed();
        QDateTime dt = QDateTime::fromString(text, Qt::ISODate);
        if (!dt.isValid())
            dt = QDateTime::fromString(text, QStringLiteral("yyyy-MM-dd HH:mm:ss"));
        return dt.isValid() ? QVariant(dt) : QVariant(text);
    }
    case FieldType::Time: {
        const QString text = QString::fromUtf8(
            reinterpret_cast<const char *>(sqlite3_column_text(stmt, column)),
            sqlite3_column_bytes(stmt, column)).trimmed();
        QTime time = QTime::fromString(text, Qt::ISODate);
        if (!time.isValid())
            time = QTime::fromString(text, QStringLiteral("HH:mm:ss"));
        return time.isValid() ? QVariant(time) : QVariant(text);
    }
    case FieldType::Blob:
        return QVariant(QByteArray(
            reinterpret_cast<const char *>(sqlite3_column_blob(stmt, column)),
            sqlite3_column_bytes(stmt, column)));
    case FieldType::String:
        break;
    }

    return QVariant(QString::fromUtf8(
        reinterpret_cast<const char *>(sqlite3_column_text(stmt, column)),
        sqlite3_column_bytes(stmt, column)));
}

bool bindValue(sqlite3_stmt *stmt, int index, const QVariant &value, FieldType type)
{
    if (!value.isValid())
        return sqlite3_bind_null(stmt, index) == SQLITE_OK;

    switch (type) {
    case FieldType::Bool:
        return sqlite3_bind_int64(stmt, index, value.toBool() ? 1 : 0) == SQLITE_OK;
    case FieldType::Int32:
    case FieldType::Int64:
        return sqlite3_bind_int64(stmt, index, value.toLongLong()) == SQLITE_OK;
    case FieldType::Double:
        return sqlite3_bind_double(stmt, index, value.toDouble()) == SQLITE_OK;
    case FieldType::Date: {
        const QByteArray text = value.toDate().toString(Qt::ISODate).toUtf8();
        return sqlite3_bind_text(stmt, index, text.constData(), text.size(), SQLITE_TRANSIENT)
               == SQLITE_OK;
    }
    case FieldType::DateTime: {
        const QByteArray text = value.toDateTime().toString(Qt::ISODate).toUtf8();
        return sqlite3_bind_text(stmt, index, text.constData(), text.size(), SQLITE_TRANSIENT)
               == SQLITE_OK;
    }
    case FieldType::Time: {
        const QByteArray text = value.toTime().toString(Qt::ISODate).toUtf8();
        return sqlite3_bind_text(stmt, index, text.constData(), text.size(), SQLITE_TRANSIENT)
               == SQLITE_OK;
    }
    case FieldType::Blob: {
        const QByteArray blob = value.toByteArray();
        return sqlite3_bind_blob(stmt, index, blob.constData(), blob.size(), SQLITE_TRANSIENT)
               == SQLITE_OK;
    }
    case FieldType::String: {
        const QByteArray text = value.toString().toUtf8();
        return sqlite3_bind_text(stmt, index, text.constData(), text.size(), SQLITE_TRANSIENT)
               == SQLITE_OK;
    }
    }
    return false;
}

/** 几何列写入：null/空几何绑 NULL（GeomFromWKB(NULL) 返回 NULL）。 */
int bindGeometry(sqlite3_stmt *stmt, int index, const Geometry &geometry)
{
    if (geometry.isNull() || geometry.isEmpty())
        return sqlite3_bind_null(stmt, index);
    const QByteArray wkb = geometry.asWkb();
    if (wkb.isEmpty())
        return SQLITE_ERROR;   // 无 GEOS 时无法序列化
    return sqlite3_bind_blob(stmt, index, wkb.constData(), wkb.size(), SQLITE_TRANSIENT);
}

QString geometryWriteExpression(int srid)
{
    return QStringLiteral("GeomFromWKB(?, %1)").arg(srid > 0 ? srid : -1);
}

bool columnIsUnique(sqlite3 *db, const QString &table, const QString &column, bool *unique,
                    QString *error)
{
    *unique = false;
    Statement list;
    if (!prepareSql(db, QStringLiteral("PRAGMA index_list(%1)").arg(quoteIdentifier(table)),
                    list.out(), error))
        return false;

    while (sqlite3_step(list.get()) == SQLITE_ROW) {
        if (sqlite3_column_int(list.get(), 2) == 0)
            continue;   // 非唯一索引
        const QString indexName = QString::fromUtf8(reinterpret_cast<const char *>(
            sqlite3_column_text(list.get(), 1)));

        Statement info;
        if (!prepareSql(db,
                        QStringLiteral("PRAGMA index_info(%1)").arg(quoteIdentifier(indexName)),
                        info.out(), error))
            return false;

        QStringList columns;
        while (sqlite3_step(info.get()) == SQLITE_ROW) {
            columns.append(QString::fromUtf8(reinterpret_cast<const char *>(
                sqlite3_column_text(info.get(), 2))));
        }
        if (columns.size() == 1 && columns.at(0).compare(column, Qt::CaseInsensitive) == 0) {
            *unique = true;
            return true;
        }
    }
    return true;
}

bool openSqliteDatabase(const QString &path, int flags, sqlite3 **out, QString *error)
{
    if (out)
        *out = nullptr;
    if (path.isEmpty()) {
        if (error)
            *error = QStringLiteral("URI 缺少数据库文件路径");
        return false;
    }
    if (!QFileInfo::exists(path)) {
        if (error)
            *error = QStringLiteral("数据库文件不存在: %1").arg(QDir::toNativeSeparators(path));
        return false;
    }

    sqlite3 *db = nullptr;
    const int rc = sqlite3_open_v2(path.toUtf8().constData(), &db, flags, nullptr);
    if (rc != SQLITE_OK) {
        if (error) {
            *error = QStringLiteral("无法打开数据库 %1: %2")
                         .arg(QDir::toNativeSeparators(path),
                              db ? QString::fromUtf8(sqlite3_errmsg(db))
                                 : QStringLiteral("未知错误"));
        }
        if (db)
            sqlite3_close_v2(db);
        return false;
    }
    sqlite3_busy_timeout(db, 5000);
    if (out)
        *out = db;
    return true;
}

bool loadSpatialiteExtension(sqlite3 *db, const DataSourceURI &uri, QString *error)
{
    if (!db) {
        if (error)
            *error = QStringLiteral("数据库未打开，无法加载 SpatiaLite 扩展");
        return false;
    }

    QString location = uri.param(QStringLiteral("spatialite"));
    if (location.isEmpty())
        location = qEnvironmentVariable("OSM_SPATIALITE_ROOT");

    if (!location.isEmpty()) {
        const QFileInfo info(location);
        if (info.isDir())
            location = QDir(location).filePath(QStringLiteral("mod_spatialite"));
    } else {
        location = QStringLiteral("mod_spatialite");   // 走 PATH
    }

    sqlite3_enable_load_extension(db, 1);
    char *rawError = nullptr;
    const int rc = sqlite3_load_extension(db, location.toUtf8().constData(),
                                          "sqlite3_modspatialite_init", &rawError);
    const QString detail = rawError ? QString::fromUtf8(rawError)
                                    : QString::fromUtf8(sqlite3_errmsg(db));
    sqlite3_free(rawError);
    sqlite3_enable_load_extension(db, 0);

    if (rc != SQLITE_OK) {
        if (error)
            *error = QStringLiteral("无法加载 SpatiaLite 扩展（%1）: %2").arg(location, detail);
        return false;
    }

    if (!execSql(db, QStringLiteral("PRAGMA trusted_schema=ON"), error))
        return false;

    Statement version;
    if (!prepareSql(db, QStringLiteral("SELECT spatialite_version()"), version.out(), error))
        return false;
    if (sqlite3_step(version.get()) != SQLITE_ROW) {
        if (error)
            *error = QStringLiteral("SpatiaLite 扩展已加载但不可用: %1")
                         .arg(QString::fromUtf8(sqlite3_errmsg(db)));
        return false;
    }
    return true;
}

struct SqliteColumnInfo
{
    QString name;
    QString type;
    int pk = 0;
};

bool readSqliteColumns(sqlite3 *db, const QString &table,
                       QVector<SqliteColumnInfo> *columns, QString *error)
{
    columns->clear();
    Statement stmt;
    if (!prepareSql(db, QStringLiteral("PRAGMA table_info(%1)").arg(quoteIdentifier(table)),
                    stmt.out(), error)) {
        return false;
    }
    int rc = SQLITE_OK;
    while ((rc = sqlite3_step(stmt.get())) == SQLITE_ROW) {
        SqliteColumnInfo info;
        const auto *name = sqlite3_column_text(stmt.get(), 1);
        const auto *type = sqlite3_column_text(stmt.get(), 2);
        info.name = name ? QString::fromUtf8(reinterpret_cast<const char *>(name))
                         : QString();
        info.type = type ? QString::fromUtf8(reinterpret_cast<const char *>(type))
                         : QString();
        info.pk = sqlite3_column_int(stmt.get(), 5);
        columns->append(info);
    }
    if (rc != SQLITE_DONE) {
        if (error) {
            *error = sqliteMessage(
                db, QStringLiteral("读取表 %1 的列信息失败").arg(table));
        }
        return false;
    }
    return true;
}

bool determineSqliteKey(sqlite3 *db, const QString &table, QString *key, QString *issue,
                        QString *error)
{
    key->clear();
    issue->clear();

    QVector<SqliteColumnInfo> columns;
    if (!readSqliteColumns(db, table, &columns, error))
        return false;

    const auto isInteger = [](const SqliteColumnInfo &column) {
        return column.type.toUpper().contains(QLatin1String("INT"));
    };
    const auto uniqueOf = [db, &table](const SqliteColumnInfo &column, bool *unique,
                                       QString *err) {
        return columnIsUnique(db, table, column.name, unique, err);
    };

    // 1. 优先 fid（原 Provider 的默认主键名）
    for (const SqliteColumnInfo &column : std::as_const(columns)) {
        if (column.name.compare(QLatin1String("fid"), Qt::CaseInsensitive) != 0
            || !isInteger(column)) {
            continue;
        }
        bool unique = false;
        if (!uniqueOf(column, &unique, error))
            return false;
        if (column.pk > 0 || unique) {
            *key = column.name;
            return true;
        }
    }

    // 2. 单列整数主键
    int primaryCount = 0;
    const SqliteColumnInfo *primaryColumn = nullptr;
    for (const SqliteColumnInfo &column : std::as_const(columns)) {
        if (column.pk > 0) {
            ++primaryCount;
            primaryColumn = &column;
        }
    }
    if (primaryCount == 1 && primaryColumn && isInteger(*primaryColumn)) {
        *key = primaryColumn->name;
        return true;
    }

    // 3. 第一个单列整数唯一索引
    for (const SqliteColumnInfo &column : std::as_const(columns)) {
        if (!isInteger(column))
            continue;
        bool unique = false;
        if (!uniqueOf(column, &unique, error))
            return false;
        if (unique) {
            *key = column.name;
            return true;
        }
    }

    *issue = QStringLiteral("缺少整数主键或单列整数唯一索引");
    return true;
}

class SqliteCatalog final : public DataProviderCatalog
{
public:
    explicit SqliteCatalog(const DataSourceURI &uri)
        : mUri(uri)
        , mPath(uri.path())
    {
    }

    ~SqliteCatalog() override
    {
        close();
    }

    bool listLayers(QVector<DataProviderLayerInfo> *layers, QString *error) override
    {
        if (!layers || !error)
            return false;
        layers->clear();
        error->clear();

        if (!mDb && !open(error))
            return false;

        // 先判断是否 SpatiaLite 库。普通 SQLite 库同样要能浏览——用户需要
        // 看到库里有哪些表、对它们执行 SQL，只是这些表不能作为图层打开。
        const bool spatialite = hasGeometryColumns(error);
        if (!error->isEmpty())
            return false;

        // 表清单以 sqlite_master 为准（普通表 + 空间表都在里面）；
        // 几何信息再从 geometry_columns 关联，两边都按名字大小写不敏感匹配。
        QHash<QString, DataProviderLayerInfo> geometryByTable;
        if (spatialite) {
            Statement stmt;
            const QString sql = QStringLiteral(
                "SELECT g.f_table_name, g.f_geometry_column, g.geometry_type, g.srid "
                "FROM geometry_columns g "
                "ORDER BY g.f_table_name COLLATE NOCASE, g.f_geometry_column COLLATE NOCASE");
            if (!prepareSql(mDb, sql, stmt.out(), error))
                return false;

            int rc = SQLITE_OK;
            while ((rc = sqlite3_step(stmt.get())) == SQLITE_ROW) {
                DataProviderLayerInfo info;
                info.name = QString::fromUtf8(
                    reinterpret_cast<const char *>(sqlite3_column_text(stmt.get(), 0)));
                info.geometryColumn = QString::fromUtf8(
                    reinterpret_cast<const char *>(sqlite3_column_text(stmt.get(), 1)));
                info.wkbType = wkbTypeFromSqliteValue(stmt.get(), 2);
                const int srid = sqlite3_column_int(stmt.get(), 3);
                if (srid > 0)
                    info.crs = CoordinateReferenceSystem::fromEpsgCode(srid);
                // 同一张表可能有多个几何列：第一列决定节点身份，其余列
                // 以「名字 + 几何列」区分成额外条目。
                const QString key = info.name.toCaseFolded();
                if (!geometryByTable.contains(key))
                    geometryByTable.insert(key, info);
                else
                    geometryByTable.insert(key + QLatin1Char('\n') + info.geometryColumn, info);
            }
            if (rc != SQLITE_DONE) {
                *error = sqliteMessage(mDb, QStringLiteral("读取 geometry_columns 失败"));
                return false;
            }
        }

        QVector<DataProviderLayerInfo> result;
        QHash<QString, QString> keyCache;
        QHash<QString, QString> issueCache;
        {
            Statement stmt;
            if (!prepareSql(mDb,
                            QStringLiteral("SELECT name FROM sqlite_master "
                                           "WHERE type = 'table' ORDER BY name COLLATE NOCASE"),
                            stmt.out(), error)) {
                return false;
            }
            int rc = SQLITE_OK;
            while ((rc = sqlite3_step(stmt.get())) == SQLITE_ROW) {
                const QString table = QString::fromUtf8(
                    reinterpret_cast<const char *>(sqlite3_column_text(stmt.get(), 0)));
                if (isInternalTable(table))
                    continue;

                const QString folded = table.toCaseFolded();
                DataProviderLayerInfo info;
                if (geometryByTable.contains(folded)) {
                    info = geometryByTable.value(folded);
                } else {
                    info.name = table;
                    info.spatial = false;
                }
                if (info.name.isEmpty())
                    info.name = table;

                if (!keyCache.contains(table)) {
                    QString key;
                    QString issue;
                    if (!determineSqliteKey(mDb, table, &key, &issue, error))
                        return false;
                    keyCache.insert(table, key);
                    // 属性表不需要主键就能浏览，因此不把「缺主键」当问题报出来。
                    issueCache.insert(table, info.spatial ? issue : QString());
                }
                info.keyColumn = keyCache.value(table);
                info.issue = issueCache.value(table);
                if (!info.spatial)
                    info.issue.clear();
                result.append(info);

                // 追加同表的其他几何列（多几何列的表在 Browser 里显示为多行）。
                for (auto it = geometryByTable.constBegin(); it != geometryByTable.constEnd(); ++it) {
                    if (!it.key().startsWith(folded + QLatin1Char('\n')))
                        continue;
                    DataProviderLayerInfo extra = it.value();
                    extra.keyColumn = keyCache.value(table);
                    extra.issue = issueCache.value(table);
                    result.append(extra);
                }
            }
            if (rc != SQLITE_DONE) {
                *error = sqliteMessage(mDb, QStringLiteral("读取 sqlite_master 失败"));
                return false;
            }
        }

        *layers = std::move(result);
        return true;
    }

private:
    /// geometry_columns 是否存在；查询失败时写入 @a error。
    bool hasGeometryColumns(QString *error)
    {
        Statement stmt;
        if (!prepareSql(mDb,
                        QStringLiteral("SELECT 1 FROM sqlite_master "
                                       "WHERE name = 'geometry_columns' COLLATE NOCASE LIMIT 1"),
                        stmt.out(), error)) {
            return false;
        }
        return sqlite3_step(stmt.get()) == SQLITE_ROW;
    }

    /// SpatiaLite / SQLite 自身维护的元数据表，不属于用户数据。
    static bool isInternalTable(const QString &name)
    {
        if (name.startsWith(QLatin1String("sqlite_"), Qt::CaseInsensitive))
            return true;
        // SpatiaLite 的元数据表：InitSpatialMetadata() 一次会建出十几张，除
        // geometry_columns 本身外还有 *_auth / *_field_infos / *_statistics /
        // *_time 等派生表，逐张列举既冗长又容易漏，这里按族前缀统一排除。
        static const QStringList families = {
            QStringLiteral("geometry_columns"),
            QStringLiteral("views_geometry_columns"),
            QStringLiteral("virts_geometry_columns"),
        };
        for (const QString &family : families) {
            if (name.startsWith(family, Qt::CaseInsensitive))
                return true;
        }
        static const QStringList internal = {
            QStringLiteral("spatial_ref_sys"),
            QStringLiteral("spatial_ref_sys_aux"),
            QStringLiteral("spatialite_history"),
            QStringLiteral("topologies"),
            QStringLiteral("topology_layers"),
            QStringLiteral("sql_statements_log"),
            QStringLiteral("data_licenses"),
            QStringLiteral("ElementaryGeometries"),
            QStringLiteral("SpatialIndex"),
            QStringLiteral("KNN"),
            QStringLiteral("KNN2"),
            QStringLiteral("sqlite_stat1"),
        };
        for (const QString &candidate : internal) {
            if (name.compare(candidate, Qt::CaseInsensitive) == 0)
                return true;
        }
        // SpatialIndex 虚拟表的 R*Tree 影子表（idx_<表>_<列>）
        if (name.startsWith(QLatin1String("idx_"), Qt::CaseInsensitive))
            return true;
        return false;
    }

    // 目录浏览优先以 SQLITE_OPEN_READONLY 打开；若只读打开失败（例如热日志恢复
    // 需要写权限），或只读连接下 SpatiaLite 扩展加载失败，则回退到
    // SQLITE_OPEN_READWRITE。目录查询仍只执行 SELECT/PRAGMA，不修改数据库内容。
    bool open(QString *error)
    {
        QString readOnlyError;
        if (openSqliteDatabase(mPath, SQLITE_OPEN_READONLY, &mDb, &readOnlyError)
            && loadSpatialiteExtension(mDb, mUri, &readOnlyError)) {
            return true;
        }
        if (mDb) {
            sqlite3_close_v2(mDb);
            mDb = nullptr;
        }

        QString readWriteError;
        if (!openSqliteDatabase(mPath, SQLITE_OPEN_READWRITE, &mDb, &readWriteError)) {
            if (error) {
                *error = readOnlyError.isEmpty() ? readWriteError : readOnlyError;
            }
            return false;
        }
        if (!loadSpatialiteExtension(mDb, mUri, error)) {
            close();
            return false;
        }
        return true;
    }

    void close()
    {
        if (mDb) {
            sqlite3_close_v2(mDb);
            mDb = nullptr;
        }
    }

    DataSourceURI mUri;
    QString mPath;
    sqlite3 *mDb = nullptr;
};

} // namespace

// ============================================================================
// 迭代器后端
// ============================================================================

class SqliteFeatureIteratorBackend : public FeatureIteratorBackend
{
public:
    SqliteFeatureIteratorBackend(const SqliteDataProvider *provider,
                                 const FeatureRequest &request)
        : mProvider(provider)
        , mRequest(request)
    {
        if (!provider->mOpen) {
            mValid = false;
            mError = QStringLiteral("数据源已关闭");
            return;
        }

        if (request.hasSubsetOfAttributes()) {
            for (int index : request.subsetOfAttributes()) {
                if (index < 0 || index >= provider->mFields.count()) {
                    mValid = false;
                    mError = QStringLiteral("属性子集索引越界: %1").arg(index);
                    return;
                }
                mSubset.insert(index);
            }
        }

        if (request.limit() == 0
            || (request.hasFilterFids() && request.filterFids().isEmpty())) {
            mNoMatches = true;
            return;
        }

        QString error;
        if (!buildStatement(&error)) {
            mValid = false;
            mError = error;
        }
    }

    bool next(Feature &feature) override
    {
        if (!mValid || mNoMatches || mFinished)
            return false;

        const int rc = sqlite3_step(mStmt);
        if (rc == SQLITE_DONE) {
            mFinished = true;
            return false;
        }
        if (rc != SQLITE_ROW) {
            mError = sqliteMessage(mProvider->mDb, QStringLiteral("读取要素失败"));
            mValid = false;
            return false;
        }

        Feature result;
        result.setId(FeatureId(qlonglong(sqlite3_column_int64(mStmt, 0))));

        if (!mRequest.noGeometry() && sqlite3_column_type(mStmt, 1) != SQLITE_NULL) {
            const QByteArray wkb(
                reinterpret_cast<const char *>(sqlite3_column_blob(mStmt, 1)),
                sqlite3_column_bytes(mStmt, 1));
            QString geometryError;
            Geometry geometry = Geometry::fromWkb(wkb, &geometryError);
            if (geometry.isNull()) {
                mError = QStringLiteral("要素 %1 的几何解析失败: %2")
                             .arg(result.id().value())
                             .arg(geometryError);
                mValid = false;
                return false;
            }
            result.setGeometry(std::move(geometry));
        }

        for (int i = 0; i < mProvider->mFields.count(); ++i) {
            const FieldType type = mProvider->mFields.at(i).type();
            const QVariant raw = columnValue(mStmt, 2 + i, type);
            QString convertError;
            const QVariant value = mProvider->mFields.convertValue(i, raw, &convertError);
            if (!convertError.isEmpty()) {
                mError = QStringLiteral("要素 %1 读取字段 %2 失败: %3")
                             .arg(result.id().value())
                             .arg(mProvider->mFields.at(i).name(), convertError);
                mValid = false;
                return false;
            }
            result.setAttribute(i, value);
        }

        if (mRequest.hasSubsetOfAttributes()) {
            QVector<QVariant> &attributes = result.attributes();
            for (int i = 0; i < attributes.size(); ++i) {
                if (!mSubset.contains(i))
                    attributes[i] = QVariant();
            }
        }

        feature = std::move(result);
        return true;
    }

    void close() override
    {
        if (mStmt) {
            sqlite3_finalize(mStmt);
            mStmt = nullptr;
        }
        mValid = false;
    }

    bool isValid() const override { return mValid; }
    QString lastError() const override { return mError; }

private:
    bool buildStatement(QString *error)
    {
        QStringList select;
        select.append(quoteIdentifier(mProvider->mKeyColumn));
        select.append(mRequest.noGeometry()
                          ? QStringLiteral("NULL")
                          : QStringLiteral("AsBinary(%1)")
                                .arg(quoteIdentifier(mProvider->mGeometryColumn)));
        for (const Field &field : mProvider->mFields.list())
            select.append(quoteIdentifier(field.name()));

        QString sql = QStringLiteral("SELECT %1 FROM %2")
                          .arg(select.join(QStringLiteral(", ")),
                               quoteIdentifier(mProvider->mTable));

        QStringList conditions;
        if (mRequest.hasFilterFids()) {
            QStringList placeholders;
            for (int i = 0; i < mRequest.filterFids().size(); ++i)
                placeholders.append(QStringLiteral("?"));
            conditions.append(QStringLiteral("%1 IN (%2)")
                                  .arg(quoteIdentifier(mProvider->mKeyColumn),
                                       placeholders.join(QStringLiteral(", "))));
        }

        const QRectF rect = mRequest.filterRect().normalized();
        const bool hasRect = mRequest.hasFilterRect();
        if (hasRect) {
            const QString mbr = mProvider->mSrid > 0
                ? QStringLiteral("BuildMbr(?, ?, ?, ?, %1)").arg(mProvider->mSrid)
                : QStringLiteral("BuildMbr(?, ?, ?, ?)");
            // SpatiaLite 对 NULL 几何返回 -1，而 SQLite 把 -1 当 true；
            // 必须显式 = 1，否则空几何行会被空间过滤选中。
            conditions.append(QStringLiteral("ST_Intersects(%1, %2) = 1")
                                  .arg(quoteIdentifier(mProvider->mGeometryColumn), mbr));
        }

        if (mRequest.after()) conditions.append(quoteIdentifier(mProvider->mKeyColumn) + " > " + QString::number(*mRequest.after()));
        if (!conditions.isEmpty())
            sql += QStringLiteral(" WHERE ") + conditions.join(QStringLiteral(" AND "));

        if (mRequest.paged()) sql += QStringLiteral(" ORDER BY ") + quoteIdentifier(mProvider->mKeyColumn);
        if (mRequest.limit() > 0)
            sql += QStringLiteral(" LIMIT %1").arg(mRequest.limit());

        if (!prepareSql(mProvider->mDb, sql, &mStmt, error))
            return false;

        int index = 1;
        if (mRequest.hasFilterFids()) {
            for (const FeatureId id : mRequest.filterFids()) {
                if (sqlite3_bind_int64(mStmt, index++, id.value()) != SQLITE_OK) {
                    *error = sqliteMessage(mProvider->mDb, QStringLiteral("绑定 fid 失败"));
                    return false;
                }
            }
        }
        if (hasRect) {
            const double values[] = {rect.left(), rect.top(), rect.right(), rect.bottom()};
            for (double value : values) {
                if (sqlite3_bind_double(mStmt, index++, value) != SQLITE_OK) {
                    *error = sqliteMessage(mProvider->mDb, QStringLiteral("绑定过滤范围失败"));
                    return false;
                }
            }
        }
        return true;
    }

    const SqliteDataProvider *mProvider = nullptr;
    FeatureRequest mRequest;
    sqlite3_stmt *mStmt = nullptr;
    QSet<int> mSubset;
    bool mValid = true;
    bool mFinished = false;
    bool mNoMatches = false;
    QString mError;
};

// ============================================================================
// 打开与元数据
// ============================================================================

SqliteDataProvider::SqliteDataProvider() = default;

SqliteDataProvider::~SqliteDataProvider()
{
    close();
}

std::unique_ptr<DataProviderCatalog> SqliteDataProvider::createCatalog(
    const DataSourceURI &uri, QString *error)
{
    if (error)
        error->clear();
    if (uri.path().isEmpty()) {
        if (error)
            *error = QStringLiteral("URI 缺少数据库文件路径");
        return nullptr;
    }
    return std::unique_ptr<DataProviderCatalog>(new SqliteCatalog(uri));
}

std::unique_ptr<DataProvider> SqliteDataProvider::fromUri(const DataSourceURI &uri,
                                                          QString *error)
{
    std::unique_ptr<SqliteDataProvider> provider(new SqliteDataProvider);
    if (!provider->openDatabase(uri, error))
        return nullptr;
    if (!provider->loadSpatialite(uri, error))
        return nullptr;
    if (!provider->loadMetadata(uri, error))
        return nullptr;
    provider->mOpen = true;
    return provider;
}

bool SqliteDataProvider::openDatabase(const DataSourceURI &uri, QString *error)
{
    mPath = uri.path();
    return openSqliteDatabase(mPath, SQLITE_OPEN_READWRITE, &mDb, error);
}

bool SqliteDataProvider::loadSpatialite(const DataSourceURI &uri, QString *error)
{
    return loadSpatialiteExtension(mDb, uri, error);
}

bool SqliteDataProvider::loadMetadata(const DataSourceURI &uri, QString *error)
{
    const QString layer = uri.param(QStringLiteral("layer")).trimmed();
    if (layer.isEmpty()) {
        if (error)
            *error = QStringLiteral("URI 缺少 layer 参数");
        return false;
    }

    // 1. 表必须存在且不是视图（本轮不支持无主键视图）。
    {
        Statement stmt;
        if (!prepareSql(mDb,
                        QStringLiteral("SELECT name, type FROM sqlite_master "
                                       "WHERE name = ? COLLATE NOCASE LIMIT 1"),
                        stmt.out(), error))
            return false;
        const QByteArray utf8 = layer.toUtf8();
        sqlite3_bind_text(stmt.get(), 1, utf8.constData(), utf8.size(), SQLITE_TRANSIENT);
        if (sqlite3_step(stmt.get()) != SQLITE_ROW) {
            if (error)
                *error = QStringLiteral("表不存在: %1").arg(layer);
            return false;
        }
        mTable = QString::fromUtf8(
            reinterpret_cast<const char *>(sqlite3_column_text(stmt.get(), 0)));
        const QString type = QString::fromUtf8(
            reinterpret_cast<const char *>(sqlite3_column_text(stmt.get(), 1)));
        if (type.compare(QLatin1String("table"), Qt::CaseInsensitive) != 0) {
            if (error)
                *error = QStringLiteral("仅支持表，不支持 %1: %2").arg(type, mTable);
            return false;
        }
    }

    // 2. geometry_columns：选 URI 指定的列，否则取第一列。
    const QString requestedGeometry = uri.param(QStringLiteral("geometry"));
    bool found = false;
    {
        Statement stmt;
        if (!prepareSql(mDb,
                        QStringLiteral("SELECT f_geometry_column, geometry_type, srid "
                                       "FROM geometry_columns "
                                       "WHERE f_table_name = ? COLLATE NOCASE"),
                        stmt.out(), error))
            return false;
        const QByteArray utf8 = mTable.toUtf8();
        sqlite3_bind_text(stmt.get(), 1, utf8.constData(), utf8.size(), SQLITE_TRANSIENT);

        while (sqlite3_step(stmt.get()) == SQLITE_ROW) {
            const QString name = QString::fromUtf8(
                reinterpret_cast<const char *>(sqlite3_column_text(stmt.get(), 0)));
            if (found || (!requestedGeometry.isEmpty()
                          && name.compare(requestedGeometry, Qt::CaseInsensitive) != 0)) {
                continue;   // 已选中第一列，或不是指定列
            }
            mGeometryColumn = name;
            mWkbType = wkbTypeFromSqliteValue(stmt.get(), 1);
            mSrid = sqlite3_column_int(stmt.get(), 2);
            found = true;
            if (requestedGeometry.isEmpty())
                break;   // 未指定则取第一列
        }
    }

    if (!found) {
        if (error) {
            *error = requestedGeometry.isEmpty()
                         ? QStringLiteral("表 %1 不是 SpatiaLite 空间表（geometry_columns 无记录）")
                               .arg(mTable)
                         : QStringLiteral("几何列不存在: %1.%2").arg(mTable, requestedGeometry);
        }
        return false;
    }

    // 3. CRS：URI 参数优先，否则由 srid 推导（srid<=0 → 无效 CRS）。
    if (uri.hasParam(QStringLiteral("crs"))) {
        mCrs = CoordinateReferenceSystem::fromAuthId(uri.param(QStringLiteral("crs")));
        if (!mCrs.isValid()) {
            if (error)
                *error = QStringLiteral("非法 CRS: %1").arg(uri.param(QStringLiteral("crs")));
            return false;
        }
    } else if (mSrid > 0) {
        mCrs = CoordinateReferenceSystem::fromEpsgCode(mSrid);
    }

    // 4. 主键：key= 或默认 fid，必须是整数主键/整数唯一列。
    struct ColumnInfo
    {
        QString name;
        QString type;
        int pk = 0;
    };
    QVector<ColumnInfo> columns;
    {
        Statement stmt;
        if (!prepareSql(mDb,
                        QStringLiteral("PRAGMA table_info(%1)").arg(quoteIdentifier(mTable)),
                        stmt.out(), error))
            return false;
        while (sqlite3_step(stmt.get()) == SQLITE_ROW) {
            ColumnInfo info;
            info.name = QString::fromUtf8(
                reinterpret_cast<const char *>(sqlite3_column_text(stmt.get(), 1)));
            info.type = QString::fromUtf8(
                reinterpret_cast<const char *>(sqlite3_column_text(stmt.get(), 2)));
            info.pk = sqlite3_column_int(stmt.get(), 5);
            columns.append(std::move(info));
        }
    }
    if (columns.isEmpty()) {
        if (error)
            *error = QStringLiteral("表 %1 没有可读的列").arg(mTable);
        return false;
    }

    const QString requestedKey = uri.param(QStringLiteral("key"), QStringLiteral("fid"));
    int keyIndex = -1;
    for (int i = 0; i < columns.size(); ++i) {
        if (columns.at(i).name.compare(requestedKey, Qt::CaseInsensitive) == 0) {
            keyIndex = i;
            break;
        }
    }
    if (keyIndex < 0) {
        if (error)
            *error = QStringLiteral("主键列不存在: %1.%2").arg(mTable, requestedKey);
        return false;
    }

    bool unique = false;
    if (!columnIsUnique(mDb, mTable, columns.at(keyIndex).name, &unique, error))
        return false;
    const bool integerType = columns.at(keyIndex).type.toUpper().contains(QLatin1String("INT"));
    if (!integerType || (columns.at(keyIndex).pk <= 0 && !unique)) {
        if (error) {
            *error = QStringLiteral("主键列 %1 必须是整数且为主键或单列唯一索引")
                         .arg(columns.at(keyIndex).name);
        }
        return false;
    }
    mKeyColumn = columns.at(keyIndex).name;

    // 5. 属性列：保持 cid 顺序，排除主键与几何列。
    for (const ColumnInfo &column : columns) {
        if (column.name.compare(mKeyColumn, Qt::CaseInsensitive) == 0
            || column.name.compare(mGeometryColumn, Qt::CaseInsensitive) == 0) {
            continue;
        }
        mFields.append(Field(column.name, fieldTypeFromDeclared(column.type)));
    }
    return true;
}

// ============================================================================
// 元数据与读取
// ============================================================================

DataProviderCapabilities SqliteDataProvider::capabilities() const
{
    return DataProviderCapability::Read
         | DataProviderCapability::AddFeatures
         | DataProviderCapability::DeleteFeatures
         | DataProviderCapability::ChangeAttributeValues
         | DataProviderCapability::ChangeGeometries
         | DataProviderCapability::Transactions
         | DataProviderCapability::SpatialFilter;
}

qint64 SqliteDataProvider::featureCount()
{
    clearLastError();
    if (!ensureOpen())
        return -1;

    Statement stmt;
    QString error;
    if (!prepareSql(mDb,
                    QStringLiteral("SELECT COUNT(*) FROM %1").arg(quoteIdentifier(mTable)),
                    stmt.out(), &error)) {
        setLastError(error);
        return -1;
    }
    if (sqlite3_step(stmt.get()) != SQLITE_ROW) {
        setLastError(sqliteMessage(mDb, QStringLiteral("统计要素数失败")));
        return -1;
    }
    return qint64(sqlite3_column_int64(stmt.get(), 0));
}

QRectF SqliteDataProvider::extent()
{
    clearLastError();
    if (!ensureOpen())
        return QRectF();

    const QString geometry = quoteIdentifier(mGeometryColumn);
    Statement stmt;
    QString error;
    if (!prepareSql(mDb,
                    QStringLiteral("SELECT MIN(MbrMinX(%1)), MIN(MbrMinY(%1)), "
                                   "MAX(MbrMaxX(%1)), MAX(MbrMaxY(%1)) FROM %2 "
                                   "WHERE %1 IS NOT NULL AND NOT ST_IsEmpty(%1)")
                        .arg(geometry, quoteIdentifier(mTable)),
                    stmt.out(), &error)) {
        setLastError(error);
        return QRectF();
    }
    if (sqlite3_step(stmt.get()) != SQLITE_ROW) {
        setLastError(sqliteMessage(mDb, QStringLiteral("计算数据范围失败")));
        return QRectF();
    }
    for (int i = 0; i < 4; ++i) {
        if (sqlite3_column_type(stmt.get(), i) == SQLITE_NULL)
            return QRectF();
    }

    const double minX = sqlite3_column_double(stmt.get(), 0);
    const double minY = sqlite3_column_double(stmt.get(), 1);
    const double maxX = sqlite3_column_double(stmt.get(), 2);
    const double maxY = sqlite3_column_double(stmt.get(), 3);
    return QRectF(minX, minY, maxX - minX, maxY - minY);
}

FeatureIterator SqliteDataProvider::getFeatures(const FeatureRequest &request)
{
    clearLastError();
    std::unique_ptr<FeatureIteratorBackend> backend =
        std::make_unique<SqliteFeatureIteratorBackend>(this, request);
    return FeatureIterator(std::move(backend));
}

// ============================================================================
// 写入
// ============================================================================

bool SqliteDataProvider::normalizeFeatures(const QVector<Feature> &input,
                                           QVector<Feature> *output,
                                           QString *error) const
{
    output->clear();
    output->reserve(input.size());

    for (int fi = 0; fi < input.size(); ++fi) {
        Feature feature = input.at(fi);
        const QVector<QVariant> raw = feature.attributes();
        if (raw.size() > mFields.count()) {
            *error = QStringLiteral("第 %1 个要素的属性数 %2 超过字段数 %3")
                         .arg(fi).arg(raw.size()).arg(mFields.count());
            return false;
        }

        QVector<QVariant> values(mFields.count());
        for (int i = 0; i < raw.size(); ++i) {
            QString convertError;
            values[i] = mFields.convertValue(i, raw.at(i), &convertError);
            if (!convertError.isEmpty()) {
                *error = QStringLiteral("第 %1 个要素：%2").arg(fi).arg(convertError);
                return false;
            }
        }
        feature.setAttributes(values);
        output->append(std::move(feature));
    }
    return true;
}

bool SqliteDataProvider::addFeatures(QVector<Feature> &features)
{
    clearLastError();
    if (!ensureOpen())
        return false;
    if (features.isEmpty())
        return true;

    QVector<Feature> prepared;
    QString error;
    if (!normalizeFeatures(features, &prepared, &error)) {
        setLastError(error);
        return false;
    }

    // 分配 id：MAX(key)+1；SAVEPOINT 提供写锁，单连接内安全。
    qint64 nextId = 1;
    {
        Statement maxStmt;
        if (!prepareSql(mDb,
                        QStringLiteral("SELECT IFNULL(MAX(%1), 0) + 1 FROM %2")
                            .arg(quoteIdentifier(mKeyColumn), quoteIdentifier(mTable)),
                        maxStmt.out(), &error)) {
            setLastError(error);
            return false;
        }
        if (sqlite3_step(maxStmt.get()) == SQLITE_ROW)
            nextId = qint64(sqlite3_column_int64(maxStmt.get(), 0));
        if (nextId <= 0)
            nextId = 1;
    }

    if (!execSql(mDb, QStringLiteral("SAVEPOINT %1").arg(QLatin1String(kSavepoint)), &error)) {
        setLastError(error);
        return false;
    }

    QStringList columns;
    QStringList values;
    columns.append(quoteIdentifier(mKeyColumn));
    values.append(QStringLiteral("?"));
    columns.append(quoteIdentifier(mGeometryColumn));
    values.append(geometryWriteExpression(mSrid));
    for (const Field &field : mFields.list()) {
        columns.append(quoteIdentifier(field.name()));
        values.append(QStringLiteral("?"));
    }

    const QString sql = QStringLiteral("INSERT INTO %1 (%2) VALUES (%3)")
                            .arg(quoteIdentifier(mTable),
                                 columns.join(QStringLiteral(", ")),
                                 values.join(QStringLiteral(", ")));

    QVector<qint64> assigned;
    assigned.reserve(prepared.size());
    bool ok = true;

    Statement stmt;
    if (!prepareSql(mDb, sql, stmt.out(), &error)) {
        setLastError(error);
        ok = false;
    }

    for (int fi = 0; ok && fi < prepared.size(); ++fi) {
        Feature &feature = prepared[fi];
        const qint64 id = nextId++;
        int index = 1;
        if (sqlite3_bind_int64(stmt.get(), index++, id) != SQLITE_OK
            || bindGeometry(stmt.get(), index++, feature.geometry()) != SQLITE_OK) {
            error = QStringLiteral("第 %1 个要素绑定几何失败（GEOS 未启用？）").arg(fi);
            ok = false;
            break;
        }
        for (int i = 0; i < mFields.count(); ++i) {
            if (!bindValue(stmt.get(), index++, feature.attribute(i), mFields.at(i).type())) {
                error = QStringLiteral("第 %1 个要素绑定字段 %2 失败")
                            .arg(fi).arg(mFields.at(i).name());
                ok = false;
                break;
            }
        }
        if (!ok)
            break;

        if (sqlite3_step(stmt.get()) != SQLITE_DONE) {
            error = sqliteMessage(mDb, QStringLiteral("插入第 %1 个要素失败").arg(fi));
            ok = false;
            break;
        }
        sqlite3_reset(stmt.get());
        sqlite3_clear_bindings(stmt.get());
        assigned.append(id);
    }

    stmt.reset();   // 先释放游标，再 RELEASE SAVEPOINT

    if (!ok) {
        QString rollbackError;
        execSql(mDb, QStringLiteral("ROLLBACK TO %1").arg(QLatin1String(kSavepoint)),
                &rollbackError);
        execSql(mDb, QStringLiteral("RELEASE %1").arg(QLatin1String(kSavepoint)),
                &rollbackError);
        setLastError(error);
        return false;
    }

    if (!execSql(mDb, QStringLiteral("RELEASE %1").arg(QLatin1String(kSavepoint)), &error)) {
        setLastError(error);
        return false;
    }

    for (int i = 0; i < features.size(); ++i)
        features[i].setId(FeatureId(assigned.at(i)));

    emit dataChanged();
    return true;
}

bool SqliteDataProvider::deleteFeatures(const QList<FeatureId> &ids)
{
    clearLastError();
    if (!ensureOpen())
        return false;
    if (ids.isEmpty())
        return true;

    QSet<qint64> uniqueIds;
    for (const FeatureId id : ids)
        uniqueIds.insert(id.value());

    QString error;
    if (!execSql(mDb, QStringLiteral("SAVEPOINT %1").arg(QLatin1String(kSavepoint)), &error)) {
        setLastError(error);
        return false;
    }

    Statement stmt;
    bool ok = prepareSql(mDb,
                         QStringLiteral("DELETE FROM %1 WHERE %2 = ?")
                             .arg(quoteIdentifier(mTable), quoteIdentifier(mKeyColumn)),
                         stmt.out(), &error);
    if (!ok)
        setLastError(error);

    for (auto it = uniqueIds.constBegin(); ok && it != uniqueIds.constEnd(); ++it) {
        sqlite3_reset(stmt.get());
        sqlite3_clear_bindings(stmt.get());
        sqlite3_bind_int64(stmt.get(), 1, *it);
        if (sqlite3_step(stmt.get()) != SQLITE_DONE) {
            error = sqliteMessage(mDb, QStringLiteral("删除要素 %1 失败").arg(*it));
            ok = false;
            break;
        }
        if (sqlite3_changes(mDb) == 0) {
            error = QStringLiteral("要素 id 不存在: %1").arg(*it);
            ok = false;
            break;
        }
    }

    if (!ok) {
        QString ignored;
        execSql(mDb, QStringLiteral("ROLLBACK TO %1").arg(QLatin1String(kSavepoint)), &ignored);
        execSql(mDb, QStringLiteral("RELEASE %1").arg(QLatin1String(kSavepoint)), &ignored);
        setLastError(error);
        return false;
    }

    if (!execSql(mDb, QStringLiteral("RELEASE %1").arg(QLatin1String(kSavepoint)), &error)) {
        setLastError(error);
        return false;
    }
    emit dataChanged();
    return true;
}

bool SqliteDataProvider::changeAttributeValues(
    const QHash<FeatureId, QHash<int, QVariant>> &changes)
{
    clearLastError();
    if (!ensureOpen())
        return false;
    if (changes.isEmpty())
        return true;

    // 先全量校验并归一，任何一项失败都不动数据库。
    QHash<qint64, QHash<int, QVariant>> prepared;
    for (auto it = changes.constBegin(); it != changes.constEnd(); ++it) {
        QHash<int, QVariant> values;
        for (auto vit = it.value().constBegin(); vit != it.value().constEnd(); ++vit) {
            if (vit.key() < 0 || vit.key() >= mFields.count()) {
                setLastError(QStringLiteral("属性索引越界: %1").arg(vit.key()));
                return false;
            }
            QString convertError;
            const QVariant value = mFields.convertValue(vit.key(), vit.value(), &convertError);
            if (!convertError.isEmpty()) {
                setLastError(convertError);
                return false;
            }
            values.insert(vit.key(), value);
        }
        prepared.insert(it.key().value(), values);
    }

    QString error;
    if (!execSql(mDb, QStringLiteral("SAVEPOINT %1").arg(QLatin1String(kSavepoint)), &error)) {
        setLastError(error);
        return false;
    }

    // 存在性校验
    {
        Statement exists;
        bool ok = prepareSql(mDb,
                             QStringLiteral("SELECT 1 FROM %1 WHERE %2 = ?")
                                 .arg(quoteIdentifier(mTable), quoteIdentifier(mKeyColumn)),
                             exists.out(), &error);
        for (auto it = prepared.constBegin(); ok && it != prepared.constEnd(); ++it) {
            sqlite3_reset(exists.get());
            sqlite3_clear_bindings(exists.get());
            sqlite3_bind_int64(exists.get(), 1, it.key());
            if (sqlite3_step(exists.get()) != SQLITE_ROW) {
                error = QStringLiteral("要素 id 不存在: %1").arg(it.key());
                ok = false;
            }
        }
        if (!ok) {
            QString ignored;
            execSql(mDb, QStringLiteral("ROLLBACK TO %1").arg(QLatin1String(kSavepoint)),
                    &ignored);
            execSql(mDb, QStringLiteral("RELEASE %1").arg(QLatin1String(kSavepoint)),
                    &ignored);
            setLastError(error);
            return false;
        }
    }

    for (auto it = prepared.constBegin(); it != prepared.constEnd(); ++it) {
        if (it.value().isEmpty())
            continue;   // 存在性已校验，没有要改的列

        QStringList assignments;
        QList<int> fieldIndices;
        for (auto vit = it.value().constBegin(); vit != it.value().constEnd(); ++vit) {
            assignments.append(QStringLiteral("%1 = ?")
                                   .arg(quoteIdentifier(mFields.at(vit.key()).name())));
            fieldIndices.append(vit.key());
        }

        Statement update;
        bool ok = prepareSql(mDb,
                             QStringLiteral("UPDATE %1 SET %2 WHERE %3 = ?")
                                 .arg(quoteIdentifier(mTable),
                                      assignments.join(QStringLiteral(", ")),
                                      quoteIdentifier(mKeyColumn)),
                             update.out(), &error);
        int index = 1;
        for (int fieldIndex : fieldIndices) {
            if (ok && !bindValue(update.get(), index++, it.value().value(fieldIndex),
                                 mFields.at(fieldIndex).type())) {
                error = QStringLiteral("绑定字段 %1 失败")
                            .arg(mFields.at(fieldIndex).name());
                ok = false;
            }
        }
        if (ok)
            sqlite3_bind_int64(update.get(), index, it.key());

        if (ok && sqlite3_step(update.get()) != SQLITE_DONE) {
            error = sqliteMessage(mDb, QStringLiteral("更新要素 %1 失败").arg(it.key()));
            ok = false;
        }
        if (!ok) {
            QString ignored;
            execSql(mDb, QStringLiteral("ROLLBACK TO %1").arg(QLatin1String(kSavepoint)),
                    &ignored);
            execSql(mDb, QStringLiteral("RELEASE %1").arg(QLatin1String(kSavepoint)),
                    &ignored);
            setLastError(error);
            return false;
        }
    }

    if (!execSql(mDb, QStringLiteral("RELEASE %1").arg(QLatin1String(kSavepoint)), &error)) {
        setLastError(error);
        return false;
    }
    emit dataChanged();
    return true;
}

bool SqliteDataProvider::changeGeometryValues(
    const QHash<FeatureId, Geometry> &geometries)
{
    clearLastError();
    if (!ensureOpen())
        return false;
    if (geometries.isEmpty())
        return true;

    QString error;
    if (!execSql(mDb, QStringLiteral("SAVEPOINT %1").arg(QLatin1String(kSavepoint)), &error)) {
        setLastError(error);
        return false;
    }

    Statement stmt;
    bool ok = prepareSql(mDb,
                         QStringLiteral("UPDATE %1 SET %2 = %3 WHERE %4 = ?")
                             .arg(quoteIdentifier(mTable),
                                  quoteIdentifier(mGeometryColumn),
                                  geometryWriteExpression(mSrid),
                                  quoteIdentifier(mKeyColumn)),
                         stmt.out(), &error);
    if (!ok)
        setLastError(error);

    for (auto it = geometries.constBegin(); ok && it != geometries.constEnd(); ++it) {
        sqlite3_reset(stmt.get());
        sqlite3_clear_bindings(stmt.get());
        if (bindGeometry(stmt.get(), 1, it.value()) != SQLITE_OK) {
            error = QStringLiteral("要素 %1 的几何序列化失败（GEOS 未启用？）")
                        .arg(it.key().value());
            ok = false;
            break;
        }
        sqlite3_bind_int64(stmt.get(), 2, it.key().value());
        if (sqlite3_step(stmt.get()) != SQLITE_DONE) {
            error = sqliteMessage(mDb,
                                  QStringLiteral("更新要素 %1 的几何失败").arg(it.key().value()));
            ok = false;
            break;
        }
        if (sqlite3_changes(mDb) == 0) {
            error = QStringLiteral("要素 id 不存在: %1").arg(it.key().value());
            ok = false;
            break;
        }
    }

    if (!ok) {
        QString ignored;
        execSql(mDb, QStringLiteral("ROLLBACK TO %1").arg(QLatin1String(kSavepoint)), &ignored);
        execSql(mDb, QStringLiteral("RELEASE %1").arg(QLatin1String(kSavepoint)), &ignored);
        setLastError(error);
        return false;
    }

    if (!execSql(mDb, QStringLiteral("RELEASE %1").arg(QLatin1String(kSavepoint)), &error)) {
        setLastError(error);
        return false;
    }
    emit dataChanged();
    return true;
}

// ============================================================================
// 事务与生命周期
// ============================================================================

bool SqliteDataProvider::beginTransaction()
{
    clearLastError();
    if (!ensureOpen())
        return false;
    if (mInTransaction) {
        setLastError(QStringLiteral("事务嵌套不受支持"));
        return false;
    }
    QString error;
    if (!execSql(mDb, QStringLiteral("BEGIN IMMEDIATE"), &error)) {
        setLastError(error);
        return false;
    }
    mInTransaction = true;
    return true;
}

bool SqliteDataProvider::commitTransaction()
{
    clearLastError();
    if (!ensureOpen())
        return false;
    if (!mInTransaction) {
        setLastError(QStringLiteral("当前没有进行中的事务"));
        return false;
    }
    QString error;
    if (!execSql(mDb, QStringLiteral("COMMIT"), &error)) {
        setLastError(error);
        return false;
    }
    mInTransaction = false;
    return true;
}

bool SqliteDataProvider::rollbackTransaction()
{
    clearLastError();
    if (!ensureOpen())
        return false;
    if (!mInTransaction) {
        setLastError(QStringLiteral("当前没有进行中的事务"));
        return false;
    }
    QString error;
    if (!execSql(mDb, QStringLiteral("ROLLBACK"), &error)) {
        setLastError(error);
        return false;
    }
    mInTransaction = false;
    return true;
}

void SqliteDataProvider::close()
{
    if (mDb) {
        if (mInTransaction) {
            sqlite3_exec(mDb, "ROLLBACK", nullptr, nullptr, nullptr);
            mInTransaction = false;
        }
        sqlite3_close_v2(mDb);
        mDb = nullptr;
    }
    mOpen = false;
}

} // namespace core
