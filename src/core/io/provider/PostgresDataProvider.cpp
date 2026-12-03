// ============================================================================
// core/io/provider/PostgresDataProvider.cpp —— PostgreSQL / PostGIS 实现
// 说明见 PostgresDataProvider.h。要点：
//   - 元数据来自 information_schema + PostGIS geometry_columns；
//   - 只接受单列整数主键/唯一键（FeatureId 是 qint64）；
//   - SELECT 对属性列显式 cast，稳定 QVariant 类型；
//   - 批量写：无事务时自动包一层事务，已有事务时用 SAVEPOINT 保证原子；
//   - 错误信息只取 QSqlError 文本，绝不回显密码。
// ============================================================================

#include "io/provider/PostgresDataProvider.h"

#include "io/provider/DataProviderCatalog.h"
#include "io/provider/DataSourceURI.h"

#include <QtCore/qatomic.h>
#include <QtCore/qdatetime.h>
#include <QtCore/qpointer.h>
#include <QtCore/qstringlist.h>
#include <QtCore/qurl.h>
#include <QtSql/qsqldatabase.h>
#include <QtSql/qsqldriver.h>
#include <QtSql/qsqlerror.h>
#include <QtSql/qsqlquery.h>

#include <algorithm>
#include <utility>

namespace core {

namespace {

QAtomicInt s_connectionCounter;

const char *const kSavepoint = "osm_wb_write";

QString queryError(const QString &context, const QSqlQuery &query)
{
    const QString detail = query.lastError().text();
    return detail.isEmpty() ? context
                            : QStringLiteral("%1: %2").arg(context, detail);
}

bool prepareQuery(QSqlQuery &query, const QString &sql, const QString &context,
                  QString *error)
{
    if (query.prepare(sql))
        return true;
    if (error)
        *error = queryError(context, query);
    return false;
}

QString escapeIdentifier(const QSqlDatabase &db, const QString &name,
                         QSqlDriver::IdentifierType type)
{
    if (const QSqlDriver *driver = db.driver())
        return driver->escapeIdentifier(name, type);
    QString escaped = name;
    escaped.replace(QLatin1Char('"'), QStringLiteral("\"\""));
    return QLatin1Char('"') + escaped + QLatin1Char('"');
}

bool isIntegerTypeName(const QString &dataType)
{
    const QString t = dataType.toLower();
    return t == QLatin1String("smallint") || t == QLatin1String("integer")
        || t == QLatin1String("bigint") || t == QLatin1String("int2")
        || t == QLatin1String("int4") || t == QLatin1String("int8");
}

QString postgresDatabaseName(const DataSourceURI &uri)
{
    QString name = uri.url().path();
    if (name.startsWith(QLatin1Char('/')))
        name.remove(0, 1);
    return name;
}

bool openPostgresDatabase(const DataSourceURI &uri, const QString &connectionName,
                          QSqlDatabase *out, QString *error)
{
    const QUrl url = uri.url();
    const QString databaseName = postgresDatabaseName(uri);
    if (databaseName.isEmpty()) {
        if (error)
            *error = QStringLiteral("URI 缺少数据库名"
                                    "（postgresql://user:pass@host:5432/dbname）");
        return false;
    }

    if (!QSqlDatabase::isDriverAvailable(QStringLiteral("QPSQL"))) {
        if (error) {
            *error = QStringLiteral(
                "QPSQL 驱动不可用：请确认 Qt 的 sqldrivers/qsqlpsql 插件与 libpq 在 PATH 中"
                "（可设置 OSM_PG_ROOT）");
        }
        return false;
    }

    QString userName = url.userName(QUrl::FullyDecoded);
    if (userName.isNull())
        userName = url.userName();
    QString password = url.password(QUrl::FullyDecoded);
    if (password.isNull())
        password = url.password();

    const QString host = url.host(QUrl::FullyDecoded);
    const int port = url.port(5432);

    bool opened = false;
    QString openError;
    {
        QSqlDatabase db = QSqlDatabase::addDatabase(QStringLiteral("QPSQL"), connectionName);
        db.setHostName(host);
        db.setPort(port);
        db.setDatabaseName(databaseName);
        if (!userName.isEmpty())
            db.setUserName(userName);
        if (!password.isEmpty())
            db.setPassword(password);
        db.setConnectOptions(QStringLiteral("connect_timeout=5"));
        opened = db.open();
        if (opened) {
            if (out)
                *out = db;
        } else {
            openError = db.lastError().text();
        }
    }

    if (!opened) {
        QSqlDatabase::removeDatabase(connectionName);
        if (error) {
            *error = QStringLiteral("无法连接 PostgreSQL %1:%2/%3: %4")
                         .arg(host.isEmpty() ? QStringLiteral("localhost") : host)
                         .arg(port)
                         .arg(databaseName, openError);
        }
        return false;
    }
    return true;
}

FieldType pgFieldType(const QString &dataType)
{
    const QString t = dataType.toLower();
    if (t == QLatin1String("boolean") || t == QLatin1String("bool"))
        return FieldType::Bool;
    if (t == QLatin1String("smallint") || t == QLatin1String("integer")
        || t == QLatin1String("int2") || t == QLatin1String("int4")) {
        return FieldType::Int32;
    }
    if (t == QLatin1String("bigint") || t == QLatin1String("int8"))
        return FieldType::Int64;
    if (t == QLatin1String("real") || t == QLatin1String("double precision")
        || t == QLatin1String("numeric") || t == QLatin1String("decimal")
        || t == QLatin1String("float4") || t == QLatin1String("float8")) {
        return FieldType::Double;
    }
    if (t == QLatin1String("date"))
        return FieldType::Date;
    if (t == QLatin1String("timestamp without time zone")
        || t == QLatin1String("timestamp with time zone")
        || t == QLatin1String("timestamp") || t == QLatin1String("timestamptz")) {
        return FieldType::DateTime;
    }
    if (t == QLatin1String("time without time zone")
        || t == QLatin1String("time with time zone")
        || t == QLatin1String("time") || t == QLatin1String("timetz")) {
        return FieldType::Time;
    }
    if (t == QLatin1String("bytea"))
        return FieldType::Blob;
    return FieldType::String;
}

/** 读取时显式 cast 的 SQL 类型，保证 QPSQL 返回稳定的 QVariant 类型。 */
QString castSqlType(FieldType type)
{
    switch (type) {
    case FieldType::Bool:     return QStringLiteral("boolean");
    case FieldType::Int32:    return QStringLiteral("integer");
    case FieldType::Int64:    return QStringLiteral("bigint");
    case FieldType::Double:   return QStringLiteral("double precision");
    case FieldType::Date:     return QStringLiteral("date");
    case FieldType::DateTime: return QStringLiteral("timestamp");
    case FieldType::Time:     return QStringLiteral("time");
    case FieldType::Blob:     return QStringLiteral("bytea");
    case FieldType::String:   break;
    }
    return QStringLiteral("text");
}

void bindField(QSqlQuery &query, int pos, const QVariant &value, FieldType type)
{
    if (!value.isValid()) {
        query.bindValue(pos, QVariant());
        return;
    }
    switch (type) {
    case FieldType::Bool:     query.bindValue(pos, value.toBool()); break;
    case FieldType::Int32:    query.bindValue(pos, value.toInt()); break;
    case FieldType::Int64:    query.bindValue(pos, value.toLongLong()); break;
    case FieldType::Double:   query.bindValue(pos, value.toDouble()); break;
    case FieldType::Date:     query.bindValue(pos, value.toDate()); break;
    case FieldType::DateTime: query.bindValue(pos, value.toDateTime()); break;
    case FieldType::Time:     query.bindValue(pos, value.toTime()); break;
    case FieldType::Blob:     query.bindValue(pos, value.toByteArray()); break;
    case FieldType::String:   query.bindValue(pos, value.toString()); break;
    }
}

bool bindGeometry(QSqlQuery &query, int pos, const Geometry &geometry,
                  QString *error)
{
    if (geometry.isNull() || geometry.isEmpty()) {
        query.bindValue(pos, QVariant());   // ST_GeomFromWKB(NULL) → NULL
        return true;
    }
    const QByteArray wkb = geometry.asWkb();
    if (wkb.isEmpty()) {
        if (error)
            *error = QStringLiteral("几何序列化失败（GEOS 未启用？）");
        return false;
    }
    query.bindValue(pos, wkb);
    return true;
}

/** 只读目录：枚举 PostGIS 空间表与可选整数主键，不读取要素。 */
class PostgresCatalog final : public DataProviderCatalog
{
public:
    explicit PostgresCatalog(const DataSourceURI &uri)
        : mUri(uri)
    {
    }

    ~PostgresCatalog() override
    {
        close();
    }

    bool listLayers(QVector<DataProviderLayerInfo> *layers, QString *error) override
    {
        if (!layers || !error)
            return false;
        layers->clear();
        error->clear();

        if (!mOpen) {
            mConnectionName = QStringLiteral("osm_wb_pg_catalog_%1")
                                  .arg(s_connectionCounter.fetchAndAddRelaxed(1));
            QSqlDatabase db;
            if (!openPostgresDatabase(mUri, mConnectionName, &db, error)) {
                mConnectionName.clear();
                return false;
            }
            mOpen = true;
        }

        const QSqlDatabase db = QSqlDatabase::database(mConnectionName, false);
        if (!db.isOpen()) {
            *error = QStringLiteral("PostgreSQL 目录连接已关闭");
            return false;
        }

        // 先列出库里所有用户表（QGIS 的 Browser 同样把属性表摆在树里），
        // 再用 geometry_columns 标注哪些是空间表。未装 PostGIS 时
        // geometry_columns 不存在，此时降级为「全部属性表」，不整表失败。
        QVector<DataProviderLayerInfo> result;
        {
            QSqlQuery query(db);
            const QString sql = QStringLiteral(
                "SELECT t.table_schema, t.table_name "
                "FROM information_schema.tables t "
                "WHERE t.table_type = 'BASE TABLE' "
                "  AND t.table_schema NOT IN ('pg_catalog', 'information_schema') "
                "  AND t.table_schema NOT LIKE 'pg\\_%' ESCAPE '\\' "
                "ORDER BY t.table_schema, t.table_name");
            if (!query.prepare(sql) || !query.exec()) {
                *error = queryError(QStringLiteral("读取表目录失败"), query);
                return false;
            }
            while (query.next()) {
                DataProviderLayerInfo info;
                info.schema = query.value(0).toString();
                info.name = query.value(1).toString();
                info.spatial = false;
                result.append(info);
            }
        }

        {
            QSqlQuery query(db);
            const QString sql = QStringLiteral(
                "SELECT g.f_table_schema, g.f_table_name, g.f_geometry_column, g.srid, g.type "
                "FROM geometry_columns g "
                "ORDER BY g.f_table_schema, g.f_table_name, g.f_geometry_column");
            if (query.prepare(sql) && query.exec()) {
                while (query.next()) {
                    DataProviderLayerInfo info;
                    info.schema = query.value(0).toString();
                    info.name = query.value(1).toString();
                    info.geometryColumn = query.value(2).toString();
                    const int srid = query.value(3).toInt();
                    info.wkbType = wkbTypeFromName(query.value(4).toString());
                    if (srid > 0)
                        info.crs = CoordinateReferenceSystem::fromEpsgCode(srid);

                    // 同表多几何列：第一列升级已有条目，其余列追加成独立条目。
                    bool merged = false;
                    for (DataProviderLayerInfo &existing : result) {
                        if (existing.schema == info.schema && existing.name == info.name
                            && !existing.spatial) {
                            existing = info;
                            merged = true;
                            break;
                        }
                    }
                    if (!merged)
                        result.append(info);
                }
            } else {
                // PostGIS 缺失或权限不足：属性表仍然可用，忽略几何标注。
                query.finish();
            }
        }

        QHash<QString, QString> keyByTable;
        {
            QSqlQuery query(db);
            const QString sql = QStringLiteral(
                "SELECT n.nspname, t.relname, a.attname "
                "FROM pg_index i "
                "JOIN pg_class t ON t.oid = i.indrelid "
                "JOIN pg_namespace n ON n.oid = t.relnamespace "
                "JOIN pg_attribute a ON a.attrelid = t.oid AND a.attnum = i.indkey[0] "
                "JOIN information_schema.columns c "
                "  ON c.table_schema = n.nspname "
                " AND c.table_name = t.relname "
                " AND c.column_name = a.attname "
                "WHERE i.indisunique AND i.indnkeyatts = 1 "
                "  AND a.attnum > 0 AND NOT a.attisdropped "
                "  AND c.data_type IN ('smallint', 'integer', 'bigint') "
                "  AND n.nspname NOT IN ('pg_catalog', 'information_schema') "
                "  AND n.nspname NOT LIKE 'pg\\_%' ESCAPE '\\' "
                "ORDER BY n.nspname, t.relname, i.indisprimary DESC, a.attnum");
            if (!query.prepare(sql) || !query.exec()) {
                *error = queryError(QStringLiteral("读取主键信息失败"), query);
                return false;
            }
            while (query.next()) {
                const QString tableKey = query.value(0).toString()
                                       + QLatin1Char('\n') + query.value(1).toString();
                if (!keyByTable.contains(tableKey))
                    keyByTable.insert(tableKey, query.value(2).toString());
            }
        }

        for (DataProviderLayerInfo &info : result) {
            const QString tableKey = info.schema + QLatin1Char('\n') + info.name;
            info.keyColumn = keyByTable.value(tableKey);
            // 属性表不需要主键就能浏览与执行 SQL，只有要作为图层打开时才卡。
            if (info.spatial && info.keyColumn.isEmpty())
                info.issue = QStringLiteral("缺少整数主键或单列整数唯一索引");
        }

        *layers = std::move(result);
        return true;
    }

private:
    void close()
    {
        if (mConnectionName.isEmpty())
            return;
        {
            QSqlDatabase db = QSqlDatabase::database(mConnectionName, false);
            if (db.isOpen())
                db.close();
        }
        QSqlDatabase::removeDatabase(mConnectionName);
        mConnectionName.clear();
        mOpen = false;
    }

    DataSourceURI mUri;
    QString mConnectionName;
    bool mOpen = false;
};

} // namespace

// ============================================================================
// 迭代器后端
// ============================================================================

class PostgresFeatureIteratorBackend : public FeatureIteratorBackend
{
public:
    PostgresFeatureIteratorBackend(PostgresDataProvider *provider,
                                   const FeatureRequest &request)
        : mProvider(provider)
        , mRequest(request)
        , mQuery(QSqlDatabase::database(provider->mConnectionName, false))
    {
        ++mProvider->mActiveIterators;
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

        if (!mQuery.next()) {
            const QSqlError error = mQuery.lastError();
            if (error.isValid()) {
                mError = QStringLiteral("读取要素失败: %1").arg(error.text());
                mValid = false;
            } else {
                mFinished = true;   // 正常结束
            }
            return false;
        }

        Feature result;
        result.setId(FeatureId(mQuery.value(0).toLongLong()));

        if (!mRequest.noGeometry() && !mQuery.value(1).isNull()) {
            const QByteArray wkb = mQuery.value(1).toByteArray();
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
            // QPSQL 对 SQL NULL 返回“有类型的 null QVariant”（isValid() 仍为
            // true），这里显式归一为无效 QVariant，与 NULL 约定保持一致。
            QVariant raw = mQuery.value(2 + i);
            if (raw.isNull())
                raw = QVariant();

            QString convertError;
            const QVariant value =
                mProvider->mFields.convertValue(i, raw, &convertError);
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
        if (mQuery.isActive())
            mQuery.finish();
        mQuery.clear();
        mValid = false;
    }

    ~PostgresFeatureIteratorBackend() override
    {
        // 先把结果集和查询对象本身释放掉，再通知 Provider：这样即使 Provider
        // 此刻正等着移除连接，也不会再有 QSqlQuery 握着已释放的驱动。
        if (mQuery.isActive())
            mQuery.finish();
        mQuery = QSqlQuery();
        if (mProvider)
            mProvider->releaseIterator();
    }

    bool isValid() const override { return mValid; }
    QString lastError() const override { return mError; }

private:
    bool buildStatement(QString *error)
    {
        QStringList select;
        select.append(mProvider->quotedKey() + QStringLiteral("::bigint"));
        select.append(mRequest.noGeometry()
                          ? QStringLiteral("NULL")
                          : QStringLiteral("ST_AsBinary(%1)")
                                .arg(mProvider->quotedGeometry()));
        for (int i = 0; i < mProvider->mFields.count(); ++i) {
            select.append(mProvider->quotedField(i) + QStringLiteral("::")
                          + castSqlType(mProvider->mFields.at(i).type()));
        }

        QString sql = QStringLiteral("SELECT %1 FROM %2")
                          .arg(select.join(QStringLiteral(", ")),
                               mProvider->qualifiedTable());

        QStringList conditions;
        if (mRequest.hasFilterFids()) {
            QStringList placeholders;
            for (int i = 0; i < mRequest.filterFids().size(); ++i)
                placeholders.append(QStringLiteral("?"));
            conditions.append(mProvider->quotedKey() + QStringLiteral(" IN (")
                              + placeholders.join(QStringLiteral(", "))
                              + QLatin1Char(')'));
        }

        const bool hasRect = mRequest.hasFilterRect();
        const QRectF rect = mRequest.filterRect().normalized();
        if (hasRect) {
            const QString envelope = mProvider->mSrid > 0
                ? QStringLiteral("ST_MakeEnvelope(?::double precision, "
                                 "?::double precision, ?::double precision, "
                                 "?::double precision, %1)")
                      .arg(mProvider->mSrid)
                : QStringLiteral("ST_MakeEnvelope(?::double precision, "
                                 "?::double precision, ?::double precision, "
                                 "?::double precision)");
            conditions.append(QStringLiteral("ST_Intersects(%1, %2)")
                                  .arg(mProvider->quotedGeometry(), envelope));
        }

        if (mRequest.after()) conditions.append(mProvider->quotedKey() + " > " + QString::number(*mRequest.after()));
        if (!conditions.isEmpty())
            sql += QStringLiteral(" WHERE ") + conditions.join(QStringLiteral(" AND "));
        if (mRequest.paged()) sql += QStringLiteral(" ORDER BY ") + mProvider->quotedKey();
        if (mRequest.limit() > 0)
            sql += QStringLiteral(" LIMIT %1").arg(mRequest.limit());

        if (!prepareQuery(mQuery, sql, QStringLiteral("准备查询失败"), error))
            return false;

        // 只向前遍历：QPSQL 在非 forward-only 模式下会把整个结果集缓存在
        // 客户端，几十万行的几何一次性读进内存会明显拖慢导入，也可能把进程撑爆。
        mQuery.setForwardOnly(true);

        int pos = 0;
        if (mRequest.hasFilterFids()) {
            for (const FeatureId id : mRequest.filterFids())
                mQuery.bindValue(pos++, id.value());
        }
        if (hasRect) {
            const double values[] = {rect.left(), rect.top(), rect.right(), rect.bottom()};
            for (double value : values)
                mQuery.bindValue(pos++, value);
        }

        if (!mQuery.exec()) {
            if (error)
                *error = queryError(QStringLiteral("执行查询失败"), mQuery);
            return false;
        }
        return true;
    }

    QPointer<PostgresDataProvider> mProvider;
    FeatureRequest mRequest;
    QSqlQuery mQuery;
    QSet<int> mSubset;
    bool mValid = true;
    bool mFinished = false;
    bool mNoMatches = false;
    QString mError;
};

// ============================================================================
// 连接与元数据
// ============================================================================

PostgresDataProvider::PostgresDataProvider() = default;

PostgresDataProvider::~PostgresDataProvider()
{
    close();
}

std::unique_ptr<DataProviderCatalog> PostgresDataProvider::createCatalog(
    const DataSourceURI &uri, QString *error)
{
    if (error)
        error->clear();
    if (postgresDatabaseName(uri).isEmpty()) {
        if (error) {
            *error = QStringLiteral("URI 缺少数据库名"
                                    "（postgresql://user:pass@host:5432/dbname）");
        }
        return nullptr;
    }
    return std::unique_ptr<DataProviderCatalog>(new PostgresCatalog(uri));
}

std::unique_ptr<DataProvider> PostgresDataProvider::fromUri(const DataSourceURI &uri,
                                                            QString *error)
{
    std::unique_ptr<PostgresDataProvider> provider(new PostgresDataProvider);
    if (!provider->openConnection(uri, error))
        return nullptr;
    if (!provider->loadMetadata(uri, error)) {
        provider->close();
        return nullptr;
    }
    provider->mOpen = true;
    return provider;
}

bool PostgresDataProvider::openConnection(const DataSourceURI &uri, QString *error)
{
    mConnectionName = QStringLiteral("osm_wb_pg_%1")
                          .arg(s_connectionCounter.fetchAndAddRelaxed(1));
    QSqlDatabase db;
    if (!openPostgresDatabase(uri, mConnectionName, &db, error)) {
        mConnectionName.clear();
        return false;
    }
    return true;
}

bool PostgresDataProvider::loadMetadata(const DataSourceURI &uri, QString *error)
{
    const QString layer = uri.param(QStringLiteral("layer")).trimmed();
    if (layer.isEmpty()) {
        if (error)
            *error = QStringLiteral("URI 缺少 layer 参数");
        return false;
    }
    mSchema = uri.param(QStringLiteral("schema"), QStringLiteral("public")).trimmed();
    if (mSchema.isEmpty())
        mSchema = QStringLiteral("public");
    mTable = layer;

    const QSqlDatabase db = QSqlDatabase::database(mConnectionName, false);
    const QString tableLabel = mSchema + QLatin1Char('.') + mTable;

    // 1. 表必须存在且是普通表（视图/外部表本轮不支持）。
    {
        QSqlQuery query(db);
        if (!prepareQuery(query,
                          QStringLiteral("SELECT table_type FROM information_schema.tables "
                                         "WHERE table_schema = ? AND table_name = ?"),
                          QStringLiteral("查询表信息失败"), error)) {
            return false;
        }
        query.addBindValue(mSchema);
        query.addBindValue(mTable);
        if (!query.exec()) {
            if (error)
                *error = queryError(QStringLiteral("查询表信息失败"), query);
            return false;
        }
        if (!query.next()) {
            if (error)
                *error = QStringLiteral("表不存在: %1").arg(tableLabel);
            return false;
        }
        const QString tableType = query.value(0).toString();
        if (tableType.compare(QLatin1String("BASE TABLE"), Qt::CaseInsensitive) != 0) {
            if (error) {
                *error = QStringLiteral("仅支持表，不支持 %1: %2")
                             .arg(tableType, tableLabel);
            }
            return false;
        }
    }

    // 2. geometry_columns：选 URI 指定的列，否则取第一列。
    const QString requestedGeometry = uri.param(QStringLiteral("geometry"));
    bool found = false;
    {
        QSqlQuery query(db);
        if (!prepareQuery(query,
                          QStringLiteral("SELECT f_geometry_column, type, srid "
                                         "FROM geometry_columns "
                                         "WHERE f_table_schema = ? AND f_table_name = ?"),
                          QStringLiteral("读取 geometry_columns 失败"
                                         "（数据库是否安装 PostGIS？）"),
                          error)) {
            return false;
        }
        query.addBindValue(mSchema);
        query.addBindValue(mTable);
        if (!query.exec()) {
            if (error) {
                *error = queryError(QStringLiteral("读取 geometry_columns 失败"
                                                   "（数据库是否安装 PostGIS？）"),
                                    query);
            }
            return false;
        }
        while (query.next()) {
            const QString name = query.value(0).toString();
            if (found || (!requestedGeometry.isEmpty()
                          && name.compare(requestedGeometry, Qt::CaseInsensitive) != 0)) {
                continue;
            }
            mGeometryColumn = name;
            bool ok = false;
            mWkbType = wkbTypeFromName(query.value(1).toString(), &ok);
            mSrid = query.value(2).toInt();
            found = true;
            if (requestedGeometry.isEmpty())
                break;
        }
    }
    if (!found) {
        if (error) {
            *error = requestedGeometry.isEmpty()
                         ? QStringLiteral("表 %1 不是 PostGIS 空间表（geometry_columns 无记录）")
                               .arg(tableLabel)
                         : QStringLiteral("几何列不存在: %1.%2").arg(tableLabel,
                                                                    requestedGeometry);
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

    // 4. 主键：key= 或 single-column integer PRIMARY KEY。
    const QString requestedKey = uri.param(QStringLiteral("key")).trimmed();
    if (!requestedKey.isEmpty()) {
        QString dataType;
        {
            QSqlQuery query(db);
            if (!prepareQuery(query,
                              QStringLiteral("SELECT data_type FROM information_schema.columns "
                                             "WHERE table_schema = ? AND table_name = ? "
                                             "AND column_name = ?"),
                              QStringLiteral("查询主键列失败"), error)) {
                return false;
            }
            query.addBindValue(mSchema);
            query.addBindValue(mTable);
            query.addBindValue(requestedKey);
            if (!query.exec()) {
                if (error)
                    *error = queryError(QStringLiteral("查询主键列失败"), query);
                return false;
            }
            if (!query.next()) {
                if (error) {
                    *error = QStringLiteral("主键列不存在: %1.%2")
                                 .arg(tableLabel, requestedKey);
                }
                return false;
            }
            dataType = query.value(0).toString();
        }

        if (!isIntegerTypeName(dataType)) {
            if (error) {
                *error = QStringLiteral("主键列 %1 必须是整数类型（实际为 %2）")
                             .arg(requestedKey, dataType);
            }
            return false;
        }

        bool unique = false;
        {
            QSqlQuery query(db);
            if (!prepareQuery(query,
                              QStringLiteral(
                                  "SELECT EXISTS ("
                                  "  SELECT 1 FROM pg_index i "
                                  "  JOIN pg_class t ON t.oid = i.indrelid "
                                  "  JOIN pg_namespace n ON n.oid = t.relnamespace "
                                  "  JOIN pg_attribute a ON a.attrelid = t.oid "
                                  "                       AND a.attnum = ANY(i.indkey) "
                                  "  WHERE n.nspname = ? AND t.relname = ? "
                                  "    AND i.indisunique AND i.indnkeyatts = 1 "
                                  "    AND a.attname = ?)"),
                              QStringLiteral("校验主键唯一性失败"), error)) {
                return false;
            }
            query.addBindValue(mSchema);
            query.addBindValue(mTable);
            query.addBindValue(requestedKey);
            if (!query.exec() || !query.next()) {
                if (error)
                    *error = queryError(QStringLiteral("校验主键唯一性失败"), query);
                return false;
            }
            unique = query.value(0).toBool();
        }
        if (!unique) {
            if (error) {
                *error = QStringLiteral("主键列 %1 必须是主键或单列唯一索引")
                             .arg(requestedKey);
            }
            return false;
        }
        mKeyColumn = requestedKey;
    } else {
        QList<QPair<QString, QString>> primaryKeys;   // name, data_type
        {
            QSqlQuery query(db);
            if (!prepareQuery(query,
                              QStringLiteral(
                                  "SELECT kcu.column_name, c.data_type "
                                  "FROM information_schema.table_constraints tc "
                                  "JOIN information_schema.key_column_usage kcu "
                                  "  ON kcu.constraint_schema = tc.constraint_schema "
                                  " AND kcu.constraint_name = tc.constraint_name "
                                  "JOIN information_schema.columns c "
                                  "  ON c.table_schema = kcu.table_schema "
                                  " AND c.table_name = kcu.table_name "
                                  " AND c.column_name = kcu.column_name "
                                  "WHERE tc.constraint_type = 'PRIMARY KEY' "
                                  "  AND tc.table_schema = ? AND tc.table_name = ? "
                                  "ORDER BY kcu.ordinal_position"),
                              QStringLiteral("查询主键失败"), error)) {
                return false;
            }
            query.addBindValue(mSchema);
            query.addBindValue(mTable);
            if (!query.exec()) {
                if (error)
                    *error = queryError(QStringLiteral("查询主键失败"), query);
                return false;
            }
            while (query.next()) {
                primaryKeys.append(qMakePair(query.value(0).toString(),
                                             query.value(1).toString()));
            }
        }

        if (primaryKeys.isEmpty()) {
            if (error) {
                *error = QStringLiteral("表 %1 没有主键，请用 key= 指定单列整数唯一键")
                             .arg(tableLabel);
            }
            return false;
        }
        if (primaryKeys.size() != 1) {
            if (error) {
                *error = QStringLiteral("表 %1 的主键是复合主键，本轮不支持；"
                                        "请用 key= 指定单列整数唯一键")
                             .arg(tableLabel);
            }
            return false;
        }
        if (!isIntegerTypeName(primaryKeys.first().second)) {
            if (error) {
                *error = QStringLiteral("主键列 %1 必须是整数类型（实际为 %2）")
                             .arg(primaryKeys.first().first, primaryKeys.first().second);
            }
            return false;
        }
        mKeyColumn = primaryKeys.first().first;
    }

    // 5. 属性列：按 ordinal_position，排除主键与几何列。
    {
        QSqlQuery query(db);
        if (!prepareQuery(query,
                          QStringLiteral(
                              "SELECT column_name, data_type, character_maximum_length, "
                              "       numeric_precision, numeric_scale "
                              "FROM information_schema.columns "
                              "WHERE table_schema = ? AND table_name = ? "
                              "ORDER BY ordinal_position"),
                          QStringLiteral("查询属性列失败"), error)) {
            return false;
        }
        query.addBindValue(mSchema);
        query.addBindValue(mTable);
        if (!query.exec()) {
            if (error)
                *error = queryError(QStringLiteral("查询属性列失败"), query);
            return false;
        }
        while (query.next()) {
            const QString name = query.value(0).toString();
            if (name == mKeyColumn || name == mGeometryColumn)
                continue;

            const QString dataType = query.value(1).toString();
            const FieldType type = pgFieldType(dataType);

            int length = 0;
            int precision = 0;
            if (!query.value(2).isNull()) {
                length = query.value(2).toInt();
            } else if ((dataType == QLatin1String("numeric")
                        || dataType == QLatin1String("decimal"))
                       && !query.value(3).isNull()) {
                length = query.value(3).toInt();
            }
            if ((dataType == QLatin1String("numeric")
                 || dataType == QLatin1String("decimal"))
                && !query.value(4).isNull()) {
                precision = query.value(4).toInt();
            }
            mFields.append(Field(name, type, length, precision));
        }
    }
    return true;
}

// ============================================================================
// SQL 片段
// ============================================================================

QString PostgresDataProvider::qualifiedTable() const
{
    const QSqlDatabase db = QSqlDatabase::database(mConnectionName, false);
    return escapeIdentifier(db, mSchema, QSqlDriver::TableName) + QLatin1Char('.')
         + escapeIdentifier(db, mTable, QSqlDriver::TableName);
}

QString PostgresDataProvider::quotedKey() const
{
    const QSqlDatabase db = QSqlDatabase::database(mConnectionName, false);
    return escapeIdentifier(db, mKeyColumn, QSqlDriver::FieldName);
}

QString PostgresDataProvider::quotedGeometry() const
{
    const QSqlDatabase db = QSqlDatabase::database(mConnectionName, false);
    return escapeIdentifier(db, mGeometryColumn, QSqlDriver::FieldName);
}

QString PostgresDataProvider::quotedField(int index) const
{
    const QSqlDatabase db = QSqlDatabase::database(mConnectionName, false);
    return escapeIdentifier(db, mFields.at(index).name(), QSqlDriver::FieldName);
}

QString PostgresDataProvider::geometryWriteExpression() const
{
    return mSrid > 0
        ? QStringLiteral("ST_GeomFromWKB(?::bytea, %1)").arg(mSrid)
        : QStringLiteral("ST_GeomFromWKB(?::bytea)");
}

bool PostgresDataProvider::fetchExistingIds(const QList<qint64> &ids,
                                            QSet<qint64> *existing,
                                            QString *error) const
{
    existing->clear();
    if (ids.isEmpty())
        return true;

    QStringList placeholders;
    for (int i = 0; i < ids.size(); ++i)
        placeholders.append(QStringLiteral("?"));

    const QString sql = QStringLiteral("SELECT %1::bigint FROM %2 WHERE %1 IN (%3)")
                            .arg(quotedKey(), qualifiedTable(),
                                 placeholders.join(QStringLiteral(", ")));

    QSqlQuery query(QSqlDatabase::database(mConnectionName, false));
    if (!prepareQuery(query, sql, QStringLiteral("校验要素 id 失败"), error))
        return false;
    for (qint64 id : ids)
        query.addBindValue(id);
    if (!query.exec()) {
        if (error)
            *error = queryError(QStringLiteral("校验要素 id 失败"), query);
        return false;
    }
    while (query.next())
        existing->insert(query.value(0).toLongLong());
    if (query.lastError().isValid()) {
        if (error)
            *error = queryError(QStringLiteral("校验要素 id 失败"), query);
        return false;
    }
    return true;
}

// ============================================================================
// 元数据与读取
// ============================================================================

DataProviderCapabilities PostgresDataProvider::capabilities() const
{
    return DataProviderCapability::Read
         | DataProviderCapability::AddFeatures
         | DataProviderCapability::DeleteFeatures
         | DataProviderCapability::ChangeAttributeValues
         | DataProviderCapability::ChangeGeometries
         | DataProviderCapability::Transactions
         | DataProviderCapability::SpatialFilter;
}

qint64 PostgresDataProvider::featureCount()
{
    clearLastError();
    if (!ensureOpen())
        return -1;

    QSqlQuery query(QSqlDatabase::database(mConnectionName, false));
    if (!query.exec(QStringLiteral("SELECT COUNT(*) FROM %1").arg(qualifiedTable()))) {
        setLastError(queryError(QStringLiteral("统计要素数失败"), query));
        return -1;
    }
    if (!query.next()) {
        setLastError(queryError(QStringLiteral("统计要素数失败"), query));
        return -1;
    }
    return query.value(0).toLongLong();
}

QRectF PostgresDataProvider::extent()
{
    clearLastError();
    if (!ensureOpen())
        return QRectF();

    const QString geometry = quotedGeometry();
    const QString sql =
        QStringLiteral("SELECT MIN(ST_XMin(%1)), MIN(ST_YMin(%1)), "
                       "MAX(ST_XMax(%1)), MAX(ST_YMax(%1)) FROM %2 "
                       "WHERE %1 IS NOT NULL AND NOT ST_IsEmpty(%1)")
            .arg(geometry, qualifiedTable());

    QSqlQuery query(QSqlDatabase::database(mConnectionName, false));
    if (!query.exec(sql)) {
        setLastError(queryError(QStringLiteral("计算数据范围失败"), query));
        return QRectF();
    }
    if (!query.next()) {
        setLastError(queryError(QStringLiteral("计算数据范围失败"), query));
        return QRectF();
    }
    for (int i = 0; i < 4; ++i) {
        if (query.value(i).isNull())
            return QRectF();
    }

    const double minX = query.value(0).toDouble();
    const double minY = query.value(1).toDouble();
    const double maxX = query.value(2).toDouble();
    const double maxY = query.value(3).toDouble();
    return QRectF(minX, minY, maxX - minX, maxY - minY);
}

FeatureIterator PostgresDataProvider::getFeatures(const FeatureRequest &request)
{
    clearLastError();
    std::unique_ptr<FeatureIteratorBackend> backend =
        std::make_unique<PostgresFeatureIteratorBackend>(this, request);
    return FeatureIterator(std::move(backend));
}

// ============================================================================
// 写入
// ============================================================================

bool PostgresDataProvider::normalizeFeatures(const QVector<Feature> &input,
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

bool PostgresDataProvider::addFeatures(QVector<Feature> &features)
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

    // 先验证几何都能序列化，避免写了一半才发现。
    for (int i = 0; i < prepared.size(); ++i) {
        const Geometry &geometry = prepared.at(i).geometry();
        if (!geometry.isNull() && !geometry.isEmpty() && geometry.asWkb().isEmpty()) {
            setLastError(QStringLiteral("第 %1 个要素的几何序列化失败（GEOS 未启用？）")
                             .arg(i));
            return false;
        }
    }

    bool autoTransaction = false;
    if (!beginWriteScope(&autoTransaction, &error)) {
        setLastError(error);
        return false;
    }

    QStringList columns;
    QStringList values;
    columns.append(quotedGeometry());
    values.append(geometryWriteExpression());
    for (int i = 0; i < mFields.count(); ++i) {
        columns.append(quotedField(i));
        values.append(QStringLiteral("?"));
    }

    const QString sql = QStringLiteral("INSERT INTO %1 (%2) VALUES (%3) RETURNING %4::bigint")
                            .arg(qualifiedTable(),
                                 columns.join(QStringLiteral(", ")),
                                 values.join(QStringLiteral(", ")),
                                 quotedKey());

    QVector<qint64> assigned;
    assigned.reserve(prepared.size());

    QSqlQuery insert(QSqlDatabase::database(mConnectionName, false));
    bool ok = prepareQuery(insert, sql, QStringLiteral("准备插入语句失败"), &error);

    for (int fi = 0; ok && fi < prepared.size(); ++fi) {
        Feature &feature = prepared[fi];
        int pos = 0;
        if (!bindGeometry(insert, pos++, feature.geometry(), &error)) {
            error = QStringLiteral("第 %1 个要素：%2").arg(fi).arg(error);
            ok = false;
            break;
        }
        for (int i = 0; i < mFields.count(); ++i)
            bindField(insert, pos++, feature.attribute(i), mFields.at(i).type());

        if (!insert.exec()) {
            error = queryError(QStringLiteral("插入第 %1 个要素失败").arg(fi), insert);
            ok = false;
            break;
        }
        if (!insert.next()) {
            error = QStringLiteral("插入第 %1 个要素失败：未返回主键").arg(fi);
            ok = false;
            break;
        }
        assigned.append(insert.value(0).toLongLong());
        insert.finish();
    }

    if (!ok) {
        QString ignored;
        endWriteScope(false, autoTransaction, &ignored);
        setLastError(error);
        return false;
    }

    if (!endWriteScope(true, autoTransaction, &error)) {
        setLastError(error);
        return false;
    }

    for (int i = 0; i < features.size(); ++i)
        features[i].setId(FeatureId(assigned.at(i)));

    emit dataChanged();
    return true;
}

bool PostgresDataProvider::deleteFeatures(const QList<FeatureId> &ids)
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
    bool autoTransaction = false;
    if (!beginWriteScope(&autoTransaction, &error)) {
        setLastError(error);
        return false;
    }

    QStringList placeholders;
    for (int i = 0; i < uniqueIds.size(); ++i)
        placeholders.append(QStringLiteral("?"));

    const QString key = quotedKey();
    const QString sql = QStringLiteral("DELETE FROM %1 WHERE %2 IN (%3) RETURNING %2::bigint")
                            .arg(qualifiedTable(), key,
                                 placeholders.join(QStringLiteral(", ")));

    QSqlQuery query(QSqlDatabase::database(mConnectionName, false));
    bool ok = prepareQuery(query, sql, QStringLiteral("准备删除语句失败"), &error);
    if (ok) {
        for (qint64 id : uniqueIds)
            query.addBindValue(id);
        if (!query.exec()) {
            error = queryError(QStringLiteral("删除要素失败"), query);
            ok = false;
        }
    }

    QSet<qint64> deleted;
    if (ok) {
        while (query.next())
            deleted.insert(query.value(0).toLongLong());
        if (query.lastError().isValid()) {
            error = queryError(QStringLiteral("删除要素失败"), query);
            ok = false;
        }
    }

    if (ok && deleted.size() != uniqueIds.size()) {
        for (qint64 id : uniqueIds) {
            if (!deleted.contains(id)) {
                error = QStringLiteral("要素 id 不存在: %1").arg(id);
                break;
            }
        }
        ok = false;
    }

    if (!ok) {
        QString ignored;
        endWriteScope(false, autoTransaction, &ignored);
        setLastError(error);
        return false;
    }

    if (!endWriteScope(true, autoTransaction, &error)) {
        setLastError(error);
        return false;
    }
    emit dataChanged();
    return true;
}

bool PostgresDataProvider::changeAttributeValues(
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
            const QVariant value = mFields.convertValue(vit.key(), vit.value(),
                                                        &convertError);
            if (!convertError.isEmpty()) {
                setLastError(convertError);
                return false;
            }
            values.insert(vit.key(), value);
        }
        prepared.insert(it.key().value(), values);
    }

    QList<qint64> allIds;
    allIds.reserve(prepared.size());
    for (auto it = prepared.constBegin(); it != prepared.constEnd(); ++it)
        allIds.append(it.key());

    QString error;
    bool autoTransaction = false;
    if (!beginWriteScope(&autoTransaction, &error)) {
        setLastError(error);
        return false;
    }

    QSet<qint64> existing;
    bool ok = fetchExistingIds(allIds, &existing, &error);
    if (ok) {
        for (qint64 id : allIds) {
            if (!existing.contains(id)) {
                error = QStringLiteral("要素 id 不存在: %1").arg(id);
                ok = false;
                break;
            }
        }
    }

    const QSqlDatabase db = QSqlDatabase::database(mConnectionName, false);
    for (auto it = prepared.constBegin(); ok && it != prepared.constEnd(); ++it) {
        if (it.value().isEmpty())
            continue;   // 存在性已校验，没有要改的列

        QList<int> indices = it.value().keys();
        std::sort(indices.begin(), indices.end());

        QStringList assignments;
        for (int index : indices) {
            assignments.append(quotedField(index) + QStringLiteral(" = ?"));
        }
        const QString sql = QStringLiteral("UPDATE %1 SET %2 WHERE %3 = ?")
                                .arg(qualifiedTable(),
                                     assignments.join(QStringLiteral(", ")),
                                     quotedKey());

        QSqlQuery update(db);
        if (!prepareQuery(update, sql, QStringLiteral("准备更新语句失败"), &error)) {
            ok = false;
            break;
        }
        int pos = 0;
        for (int index : indices) {
            bindField(update, pos++, it.value().value(index),
                      mFields.at(index).type());
        }
        update.bindValue(pos, it.key());
        if (!update.exec()) {
            error = queryError(QStringLiteral("更新要素 %1 失败").arg(it.key()), update);
            ok = false;
            break;
        }
        if (update.numRowsAffected() == 0) {
            error = QStringLiteral("要素 id 不存在: %1").arg(it.key());
            ok = false;
        }
    }

    if (!ok) {
        QString ignored;
        endWriteScope(false, autoTransaction, &ignored);
        setLastError(error);
        return false;
    }

    if (!endWriteScope(true, autoTransaction, &error)) {
        setLastError(error);
        return false;
    }
    emit dataChanged();
    return true;
}

bool PostgresDataProvider::changeGeometryValues(
    const QHash<FeatureId, Geometry> &geometries)
{
    clearLastError();
    if (!ensureOpen())
        return false;
    if (geometries.isEmpty())
        return true;

    for (auto it = geometries.constBegin(); it != geometries.constEnd(); ++it) {
        const Geometry &geometry = it.value();
        if (!geometry.isNull() && !geometry.isEmpty() && geometry.asWkb().isEmpty()) {
            setLastError(QStringLiteral("要素 %1 的几何序列化失败（GEOS 未启用？）")
                             .arg(it.key().value()));
            return false;
        }
    }

    QList<qint64> allIds;
    allIds.reserve(geometries.size());
    for (auto it = geometries.constBegin(); it != geometries.constEnd(); ++it)
        allIds.append(it.key().value());

    QString error;
    bool autoTransaction = false;
    if (!beginWriteScope(&autoTransaction, &error)) {
        setLastError(error);
        return false;
    }

    QSet<qint64> existing;
    bool ok = fetchExistingIds(allIds, &existing, &error);
    if (ok) {
        for (qint64 id : allIds) {
            if (!existing.contains(id)) {
                error = QStringLiteral("要素 id 不存在: %1").arg(id);
                ok = false;
                break;
            }
        }
    }

    const QString sql = QStringLiteral("UPDATE %1 SET %2 = %3 WHERE %4 = ?")
                            .arg(qualifiedTable(), quotedGeometry(),
                                 geometryWriteExpression(), quotedKey());

    QSqlQuery update(QSqlDatabase::database(mConnectionName, false));
    if (ok)
        ok = prepareQuery(update, sql, QStringLiteral("准备更新几何语句失败"),
                          &error);

    for (auto it = geometries.constBegin(); ok && it != geometries.constEnd(); ++it) {
        if (!bindGeometry(update, 0, it.value(), &error)) {
            error = QStringLiteral("要素 %1：%2").arg(it.key().value()).arg(error);
            ok = false;
            break;
        }
        update.bindValue(1, it.key().value());
        if (!update.exec()) {
            error = queryError(
                QStringLiteral("更新要素 %1 的几何失败").arg(it.key().value()), update);
            ok = false;
            break;
        }
        if (update.numRowsAffected() == 0) {
            error = QStringLiteral("要素 id 不存在: %1").arg(it.key().value());
            ok = false;
        }
    }

    if (!ok) {
        QString ignored;
        endWriteScope(false, autoTransaction, &ignored);
        setLastError(error);
        return false;
    }

    if (!endWriteScope(true, autoTransaction, &error)) {
        setLastError(error);
        return false;
    }
    emit dataChanged();
    return true;
}

// ============================================================================
// 事务与生命周期
// ============================================================================

bool PostgresDataProvider::beginWriteScope(bool *autoTransaction, QString *error)
{
    *autoTransaction = !mInTransaction;
    if (!*autoTransaction) {
        QSqlQuery query(QSqlDatabase::database(mConnectionName, false));
        if (!query.exec(QStringLiteral("SAVEPOINT %1").arg(QLatin1String(kSavepoint)))) {
            if (error)
                *error = queryError(QStringLiteral("创建保存点失败"), query);
            return false;
        }
        return true;
    }

    QSqlDatabase db = QSqlDatabase::database(mConnectionName, false);
    if (!db.transaction()) {
        if (error)
            *error = QStringLiteral("开启事务失败: %1").arg(db.lastError().text());
        return false;
    }
    return true;
}

bool PostgresDataProvider::endWriteScope(bool success, bool autoTransaction,
                                         QString *error)
{
    QSqlDatabase db = QSqlDatabase::database(mConnectionName, false);

    if (autoTransaction) {
        if (success) {
            if (db.commit())
                return true;
            if (error)
                *error = QStringLiteral("提交事务失败: %1").arg(db.lastError().text());
            db.rollback();
            return false;
        }
        db.rollback();
        return true;
    }

    QSqlQuery query(db);
    if (success) {
        if (!query.exec(QStringLiteral("RELEASE SAVEPOINT %1")
                            .arg(QLatin1String(kSavepoint)))) {
            if (error)
                *error = queryError(QStringLiteral("释放保存点失败"), query);
            return false;
        }
        return true;
    }

    // 失败：回到保存点并释放；外层事务保持可用。
    query.exec(QStringLiteral("ROLLBACK TO SAVEPOINT %1").arg(QLatin1String(kSavepoint)));
    query.exec(QStringLiteral("RELEASE SAVEPOINT %1").arg(QLatin1String(kSavepoint)));
    return true;
}

bool PostgresDataProvider::beginTransaction()
{
    clearLastError();
    if (!ensureOpen())
        return false;
    if (mInTransaction) {
        setLastError(QStringLiteral("事务嵌套不受支持"));
        return false;
    }

    QSqlDatabase db = QSqlDatabase::database(mConnectionName, false);
    if (!db.transaction()) {
        setLastError(QStringLiteral("开启事务失败: %1").arg(db.lastError().text()));
        return false;
    }
    mInTransaction = true;
    return true;
}

bool PostgresDataProvider::commitTransaction()
{
    clearLastError();
    if (!ensureOpen())
        return false;
    if (!mInTransaction) {
        setLastError(QStringLiteral("当前没有进行中的事务"));
        return false;
    }

    QSqlDatabase db = QSqlDatabase::database(mConnectionName, false);
    if (!db.commit()) {
        setLastError(QStringLiteral("提交事务失败: %1").arg(db.lastError().text()));
        return false;
    }
    mInTransaction = false;
    return true;
}

bool PostgresDataProvider::rollbackTransaction()
{
    clearLastError();
    if (!ensureOpen())
        return false;
    if (!mInTransaction) {
        setLastError(QStringLiteral("当前没有进行中的事务"));
        return false;
    }

    QSqlDatabase db = QSqlDatabase::database(mConnectionName, false);
    if (!db.rollback()) {
        setLastError(QStringLiteral("回滚事务失败: %1").arg(db.lastError().text()));
        return false;
    }
    mInTransaction = false;
    return true;
}

void PostgresDataProvider::close()
{
    if (mConnectionName.isEmpty()) {
        mOpen = false;
        return;
    }

    {
        QSqlDatabase db = QSqlDatabase::database(mConnectionName, false);
        if (db.isValid()) {
            if (mInTransaction) {
                db.rollback();
                mInTransaction = false;
            }
            db.close();
        }
    }

    // 还有迭代器活着就不能移除连接：QSqlQuery 里保存的是 QSqlDriver 裸指针，
    // removeDatabase() 之后查询对象析构会访问已释放的内存，进程直接 0xC0000005。
    // 这里只登记待关闭，由最后一个迭代器的析构回调真正执行。
    mOpen = false;
    if (mActiveIterators > 0) {
        mClosePending = true;
        return;
    }

    QSqlDatabase::removeDatabase(mConnectionName);
    mConnectionName.clear();
}

void PostgresDataProvider::releaseIterator()
{
    if (mActiveIterators > 0)
        --mActiveIterators;
    if (mActiveIterators > 0 || !mClosePending)
        return;

    mClosePending = false;
    if (mConnectionName.isEmpty())
        return;
    QSqlDatabase::removeDatabase(mConnectionName);
    mConnectionName.clear();
}

} // namespace core
