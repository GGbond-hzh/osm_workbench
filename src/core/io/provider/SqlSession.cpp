#include "io/provider/SqlSession.h"

#include "io/provider/DataSourceURI.h"

#include <QtCore/qfile.h>
#include <QtCore/qfileinfo.h>
#include <QtCore/qurl.h>
#include <QtSql/QSqlDatabase>
#include <QtSql/QSqlError>
#include <QtSql/QSqlQuery>
#include <QtSql/QSqlRecord>

#include <atomic>

#ifdef OSM_WB_HAVE_SQLITE
#include <sqlite3.h>
#endif

namespace core {

namespace {

QString providerKeyOf(const DataSourceURI &uri)
{
    return uri.providerKey().trimmed().toLower();
}

bool isPostgresKey(const QString &key)
{
    return key == QLatin1String("postgresql") || key == QLatin1String("postgres");
}


// ---------------------------------------------------------------------------
// 标识符与类型名
// ---------------------------------------------------------------------------

bool validIdentifier(const QString &identifier, QString *error)
{
    const QString trimmed = identifier.trimmed();
    if (trimmed.isEmpty()) {
        if (error)
            *error = QStringLiteral("名称不能为空");
        return false;
    }
    if (trimmed.at(0).isDigit()) {
        if (error)
            *error = QStringLiteral("名称不能以数字开头：%1").arg(trimmed);
        return false;
    }
    for (const QChar ch : trimmed) {
        if (ch == QLatin1Char('"') || ch == QLatin1Char('\'') || ch == QLatin1Char(';')
            || ch == QLatin1Char('\n') || ch == QLatin1Char('\r') || ch == QLatin1Char(' ') 
            || ch == QLatin1Char('\t')) {
            if (error)
                *error = QStringLiteral("名称不能包含引号、分号或空白：%1").arg(trimmed);
            return false;
        }
    }
    return true;
}

QString quoteDouble(const QString &identifier)
{
    QString escaped = identifier;
    escaped.replace(QLatin1Char('"'), QStringLiteral("\"\""));
    return QLatin1Char('"') + escaped + QLatin1Char('"');
}

QString sqliteTypeName(SqlFieldType type)
{
    switch (type) {
    case SqlFieldType::Text:    return QStringLiteral("TEXT");
    case SqlFieldType::Integer: return QStringLiteral("INTEGER");
    case SqlFieldType::Real:    return QStringLiteral("REAL");
    case SqlFieldType::Boolean: return QStringLiteral("INTEGER");
    case SqlFieldType::Date:    return QStringLiteral("TEXT");
    }
    return QStringLiteral("TEXT");
}

QString postgresTypeName(SqlFieldType type)
{
    switch (type) {
    case SqlFieldType::Text:    return QStringLiteral("text");
    case SqlFieldType::Integer: return QStringLiteral("integer");
    case SqlFieldType::Real:    return QStringLiteral("double precision");
    case SqlFieldType::Boolean: return QStringLiteral("boolean");
    case SqlFieldType::Date:    return QStringLiteral("date");
    }
    return QStringLiteral("text");
}

#ifdef OSM_WB_HAVE_SQLITE

// ---------------------------------------------------------------------------
// SQLite 会话（原生 sqlite3 + 尽力加载 mod_spatialite）
// ---------------------------------------------------------------------------

QString spatialiteLocation(const DataSourceURI &uri)
{
    const QString explicitPath = uri.param(QStringLiteral("spatialite"));
    if (!explicitPath.isEmpty())
        return explicitPath;

    const QString root = qEnvironmentVariable("OSM_SPATIALITE_ROOT");
    if (root.isEmpty())
        return QStringLiteral("mod_spatialite");

    const QFileInfo info(root);
    if (info.isDir())
        return info.absoluteFilePath() + QStringLiteral("/mod_spatialite");
    return root;
}

class SqliteSession final : public SqlSession
{
public:
    explicit SqliteSession(QString path, bool spatialite)
        : mPath(std::move(path))
        , mSpatialite(spatialite)
    {
    }

    ~SqliteSession() override { close(); }

    static std::unique_ptr<SqlSession> open(const DataSourceURI &uri, QString *error)
    {
        const QString path = uri.path();
        if (path.isEmpty()) {
            if (error)
                *error = QStringLiteral("SQLite URI 缺少数据库文件路径");
            return nullptr;
        }
        if (!QFileInfo::exists(path)) {
            if (error)
                *error = QStringLiteral("数据库文件不存在：%1").arg(path);
            return nullptr;
        }

        sqlite3 *db = nullptr;
        const int rc = sqlite3_open_v2(QFile::encodeName(path).constData(), &db,
                                       SQLITE_OPEN_READWRITE, nullptr);
        if (rc != SQLITE_OK) {
            if (error) {
                *error = QStringLiteral("打开 SQLite 数据库失败：%1")
                             .arg(QString::fromUtf8(db ? sqlite3_errmsg(db) : "无法分配句柄"));
            }
            sqlite3_close(db);
            return nullptr;
        }
        sqlite3_busy_timeout(db, 5000);

        // SpatiaLite 只影响 ST_* 函数与 AddGeometryColumn；普通 SQL 不需要它，
        // 因此加载失败只记录状态，不阻断会话。
        bool spatialite = false;
        {
            char *raw = nullptr;
            sqlite3_enable_load_extension(db, 1);
            const QByteArray location = spatialiteLocation(uri).toUtf8();
            int loadRc = sqlite3_load_extension(db, location.constData(),
                                                "sqlite3_modspatialite_init", &raw);
            if (loadRc != SQLITE_OK) {
                sqlite3_free(raw);
                raw = nullptr;
                loadRc = sqlite3_load_extension(db, location.constData(), nullptr, &raw);
            }
            sqlite3_enable_load_extension(db, 0);
            sqlite3_free(raw);
            spatialite = loadRc == SQLITE_OK;
            if (spatialite)
                sqlite3_exec(db, "PRAGMA trusted_schema=ON", nullptr, nullptr, nullptr);
        }

        auto session = std::unique_ptr<SqliteSession>(new SqliteSession(path, spatialite));
        session->mDb = db;
        return session;
    }

    QString providerKey() const override { return QStringLiteral("sqlite"); }
    bool isValid() const override { return mDb != nullptr; }
    bool hasSpatialite() const { return mSpatialite; }

    bool execute(const QString &sql, SqlResultSet *result, QString *error) override
    {
        if (error)
            error->clear();
        if (!mDb) {
            if (error)
                *error = QStringLiteral("SQLite 会话已关闭");
            return false;
        }
        if (result)
            *result = SqlResultSet{sql.trimmed(), {}, {}, false, -1};

        sqlite3_stmt *stmt = nullptr;
        const QByteArray encoded = sql.toUtf8();
        const int rc = sqlite3_prepare_v2(mDb, encoded.constData(), encoded.size(), &stmt, nullptr);
        if (rc != SQLITE_OK) {
            if (error)
                *error = QString::fromUtf8(sqlite3_errmsg(mDb));
            return false;
        }
        if (!stmt) {
            // 只有注释或空白：当作空语句成功。
            return true;
        }

        const int columns = sqlite3_column_count(stmt);
        if (result)
            for (int i = 0; i < columns; ++i)
                result->columns.append(QString::fromUtf8(sqlite3_column_name(stmt, i)));

        int step = SQLITE_ROW;
        while ((step = sqlite3_step(stmt)) == SQLITE_ROW) {
            if (!result || columns == 0)
                continue;
            if (result->rows.size() >= kMaxSqlRows) {
                result->truncated = true;
                continue;   // 继续 step 以完成语句（如 UPDATE ... RETURNING）
            }
            QVector<QVariant> row;
            row.reserve(columns);
            for (int i = 0; i < columns; ++i) {
                switch (sqlite3_column_type(stmt, i)) {
                case SQLITE_INTEGER:
                    row.append(QVariant(qlonglong(sqlite3_column_int64(stmt, i))));
                    break;
                case SQLITE_FLOAT:
                    row.append(QVariant(sqlite3_column_double(stmt, i)));
                    break;
                case SQLITE_TEXT:
                    row.append(QVariant(QString::fromUtf8(reinterpret_cast<const char *>(
                        sqlite3_column_text(stmt, i)))));
                    break;
                case SQLITE_BLOB: {
                    const auto *blob = static_cast<const char *>(sqlite3_column_blob(stmt, i));
                    const int size = sqlite3_column_bytes(stmt, i);
                    row.append(QVariant(QByteArray(blob, size)));
                    break;
                }
                default:
                    row.append(QVariant());
                    break;
                }
            }
            result->rows.append(std::move(row));
        }

        if (step != SQLITE_DONE) {
            if (error)
                *error = QString::fromUtf8(sqlite3_errmsg(mDb));
            sqlite3_finalize(stmt);
            return false;
        }
        sqlite3_finalize(stmt);
        if (result && columns == 0)
            result->affectedRows = sqlite3_changes(mDb);
        return true;
    }

    void close() override
    {
        if (mDb) {
            sqlite3_close(mDb);
            mDb = nullptr;
        }
    }

private:
    QString mPath;
    bool mSpatialite = false;
    sqlite3 *mDb = nullptr;
};

#endif // OSM_WB_HAVE_SQLITE

// ---------------------------------------------------------------------------
// PostgreSQL 会话（Qt6::Sql / QPSQL）
// ---------------------------------------------------------------------------

class PostgresSession final : public SqlSession
{
public:
    ~PostgresSession() override { close(); }

    static std::unique_ptr<SqlSession> open(const DataSourceURI &uri, QString *error)
    {
        if (!QSqlDatabase::isDriverAvailable(QStringLiteral("QPSQL"))) {
            if (error) {
                *error = QStringLiteral(
                    "QPSQL 驱动不可用：请确认 Qt 的 sqldrivers/qsqlpsql 插件与 libpq 在 PATH 中"
                    "（可设置 OSM_PG_ROOT）");
            }
            return nullptr;
        }

        const QUrl url = uri.url();
        QString database = url.path(QUrl::FullyDecoded);
        while (database.startsWith(QLatin1Char('/')))
            database.remove(0, 1);
        if (database.isEmpty()) {
            if (error)
                *error = QStringLiteral("URI 缺少数据库名"
                                        "（postgresql://user:pass@host:5432/dbname）");
            return nullptr;
        }

        static std::atomic<quint64> counter{0};
        const QString connectionName =
            QStringLiteral("osm_wb_sql_%1").arg(counter.fetch_add(1));

        QString openError;
        {
            QSqlDatabase db = QSqlDatabase::addDatabase(QStringLiteral("QPSQL"), connectionName);
            db.setHostName(url.host(QUrl::FullyDecoded));
            db.setPort(url.port(5432));
            db.setDatabaseName(database);
            const QString userName = url.userName(QUrl::FullyDecoded);
            const QString password = url.password(QUrl::FullyDecoded);
            if (!userName.isEmpty())
                db.setUserName(userName);
            if (!password.isEmpty())
                db.setPassword(password);
            db.setConnectOptions(QStringLiteral("connect_timeout=5"));
            if (!db.open())
                openError = db.lastError().text();
        }

        if (!openError.isEmpty()) {
            QSqlDatabase::removeDatabase(connectionName);
            if (error) {
                *error = QStringLiteral("无法连接 PostgreSQL %1:%2/%3: %4")
                             .arg(url.host().isEmpty() ? QStringLiteral("localhost") : url.host())
                             .arg(url.port(5432))
                             .arg(database, openError);
            }
            return nullptr;
        }

        auto session = std::unique_ptr<PostgresSession>(new PostgresSession(connectionName));
        return session;
    }

    QString providerKey() const override { return QStringLiteral("postgresql"); }
    bool isValid() const override
    {
        const QSqlDatabase db = QSqlDatabase::database(mConnectionName, false);
        return db.isValid() && db.isOpen();
    }

    bool execute(const QString &sql, SqlResultSet *result, QString *error) override
    {
        if (error)
            error->clear();
        const QSqlDatabase db = QSqlDatabase::database(mConnectionName, false);
        if (!db.isOpen()) {
            if (error)
                *error = QStringLiteral("PostgreSQL 会话已关闭");
            return false;
        }
        if (result)
            *result = SqlResultSet{sql.trimmed(), {}, {}, false, -1};

        QSqlQuery query(db);
        if (!query.exec(sql)) {
            if (error)
                *error = query.lastError().text();
            return false;
        }
        if (query.isSelect()) {
            const QSqlRecord record = query.record();
            if (result)
                for (int i = 0; i < record.count(); ++i)
                    result->columns.append(record.fieldName(i));
            while (query.next()) {
                if (!result)
                    break;
                if (result->rows.size() >= kMaxSqlRows) {
                    result->truncated = true;
                    break;
                }
                QVector<QVariant> row;
                row.reserve(record.count());
                for (int i = 0; i < record.count(); ++i) {
                    const QVariant value = query.value(i);
                    // QPSQL 对 SQL NULL 返回有类型的无效值；统一成无效 QVariant。
                    row.append(value.isNull() ? QVariant() : value);
                }
                result->rows.append(std::move(row));
            }
        } else if (result) {
            const int affected = query.numRowsAffected();
            result->affectedRows = affected < 0 ? -1 : affected;
        }
        return true;
    }

    void close() override
    {
        if (mConnectionName.isEmpty())
            return;
        {
            QSqlDatabase db = QSqlDatabase::database(mConnectionName, false);
            if (db.isValid() && db.isOpen())
                db.close();
        }
        QSqlDatabase::removeDatabase(mConnectionName);
        mConnectionName.clear();
    }

private:
    explicit PostgresSession(QString connectionName)
        : mConnectionName(std::move(connectionName))
    {
    }

    QString mConnectionName;
};

} // namespace

QString sqlFieldTypeName(SqlFieldType type)
{
    switch (type) {
    case SqlFieldType::Text:    return QStringLiteral("文本");
    case SqlFieldType::Integer: return QStringLiteral("整数");
    case SqlFieldType::Real:    return QStringLiteral("小数");
    case SqlFieldType::Boolean: return QStringLiteral("布尔");
    case SqlFieldType::Date:    return QStringLiteral("日期");
    }
    return QStringLiteral("文本");
}

bool sqlFieldTypeFromName(const QString &name, SqlFieldType *type)
{
    const QString key = name.trimmed().toLower();
    SqlFieldType value;
    if (key == QStringLiteral("文本") || key == QLatin1String("text"))
        value = SqlFieldType::Text;
    else if (key == QStringLiteral("整数") || key == QLatin1String("integer"))
        value = SqlFieldType::Integer;
    else if (key == QStringLiteral("小数") || key == QLatin1String("real"))
        value = SqlFieldType::Real;
    else if (key == QStringLiteral("布尔") || key == QLatin1String("boolean"))
        value = SqlFieldType::Boolean;
    else if (key == QStringLiteral("日期") || key == QLatin1String("date"))
        value = SqlFieldType::Date;
    else
        return false;
    if (type)
        *type = value;
    return true;
}

SqlSession::~SqlSession() = default;

std::unique_ptr<SqlSession> SqlSession::open(const DataSourceURI &uri, QString *error)
{
    if (error)
        error->clear();
    const QString key = providerKeyOf(uri);
    if (key == QLatin1String("sqlite")) {
#ifdef OSM_WB_HAVE_SQLITE
        return SqliteSession::open(uri, error);
#else
        if (error)
            *error = QStringLiteral("本次构建未启用 SQLite 支持（未找到 sqlite3 开发文件）");
        return nullptr;
#endif
    }
    if (isPostgresKey(key))
        return PostgresSession::open(uri, error);

    if (error)
        *error = QStringLiteral("不支持的数据库类型：%1").arg(key);
    return nullptr;
}

// ---------------------------------------------------------------------------
// 脚本拆分与依次执行
// ---------------------------------------------------------------------------

QStringList splitSqlStatements(const QString &script)
{
    QStringList statements;
    QString current;
    enum class Quote { None, Single, Double, Backtick, Bracket, Dollar };
    Quote quote = Quote::None;
    QString dollarTag;

    const qsizetype size = script.size();
    for (qsizetype i = 0; i < size; ++i) {
        const QChar ch = script.at(i);
        const QChar next = i + 1 < size ? script.at(i + 1) : QChar();

        switch (quote) {
        case Quote::Single:
            current.append(ch);
            if (ch == QLatin1Char('\'')) {
                if (next == QLatin1Char('\'')) {
                    current.append(next);
                    ++i;
                } else {
                    quote = Quote::None;
                }
            }
            continue;
        case Quote::Double:
            current.append(ch);
            if (ch == QLatin1Char('"')) {
                if (next == QLatin1Char('"')) {
                    current.append(next);
                    ++i;
                } else {
                    quote = Quote::None;
                }
            }
            continue;
        case Quote::Backtick:
            current.append(ch);
            if (ch == QLatin1Char('`'))
                quote = Quote::None;
            continue;
        case Quote::Bracket:
            current.append(ch);
            if (ch == QLatin1Char(']'))
                quote = Quote::None;
            continue;
        case Quote::Dollar:
            if (ch == QLatin1Char('$') && script.mid(i, dollarTag.size()) == dollarTag) {
                current.append(dollarTag);
                i += dollarTag.size() - 1;
                quote = Quote::None;
            } else {
                current.append(ch);
            }
            continue;
        case Quote::None:
            break;
        }

        // quote == None
        if (ch == QLatin1Char('-') && next == QLatin1Char('-')) {
            while (i < size && script.at(i) != QLatin1Char('\n'))
                ++i;
            current.append(QLatin1Char('\n'));
            continue;
        }
        if (ch == QLatin1Char('/') && next == QLatin1Char('*')) {
            i += 2;
            while (i + 1 < size
                   && !(script.at(i) == QLatin1Char('*') && script.at(i + 1) == QLatin1Char('/')))
                ++i;
            ++i;
            current.append(QLatin1Char(' '));
            continue;
        }
        if (ch == QLatin1Char('\'')) {
            quote = Quote::Single;
            current.append(ch);
            continue;
        }
        if (ch == QLatin1Char('"')) {
            quote = Quote::Double;
            current.append(ch);
            continue;
        }
        if (ch == QLatin1Char('`')) {
            quote = Quote::Backtick;
            current.append(ch);
            continue;
        }
        if (ch == QLatin1Char('[')) {
            quote = Quote::Bracket;
            current.append(ch);
            continue;
        }
        if (ch == QLatin1Char('$')) {
            // $$…$$ 或 $tag$…$tag$ 的美元引用
            qsizetype end = i + 1;
            while (end < size && (script.at(end).isLetterOrNumber() || script.at(end) == QLatin1Char('_')))
                ++end;
            if (end < size && script.at(end) == QLatin1Char('$')) {
                dollarTag = script.mid(i, end - i + 1);
                current.append(dollarTag);
                i = end;
                quote = Quote::Dollar;
                continue;
            }
            current.append(ch);
            continue;
        }
        if (ch == QLatin1Char(';')) {
            const QString trimmed = current.trimmed();
            if (!trimmed.isEmpty())
                statements.append(trimmed);
            current.clear();
            continue;
        }
        current.append(ch);
    }

    const QString tail = current.trimmed();
    if (!tail.isEmpty())
        statements.append(tail);
    return statements;
}

bool executeScript(SqlSession &session, const QString &script,
                   QVector<SqlResultSet> *results, QString *error)
{
    if (error)
        error->clear();
    const QStringList statements = splitSqlStatements(script);
    if (statements.isEmpty()) {
        if (error)
            *error = QStringLiteral("请输入要执行的 SQL");
        return false;
    }
    for (qsizetype i = 0; i < statements.size(); ++i) {
        SqlResultSet result;
        QString statementError;
        if (!session.execute(statements.at(i), &result, &statementError)) {
            if (error) {
                *error = statements.size() > 1
                    ? QStringLiteral("第 %1 条语句失败：%2").arg(i + 1).arg(statementError)
                    : statementError;
            }
            return false;
        }
        if (results)
            results->append(std::move(result));
    }
    return true;
}

// ---------------------------------------------------------------------------
// 建表
// ---------------------------------------------------------------------------

bool createTable(const DataSourceURI &uri, const TableDefinition &definition, QString *error)
{
    if (error)
        error->clear();

    if (!validIdentifier(definition.name, error))
        return false;
    if (definition.spatial && !validIdentifier(definition.geometryColumn, error))
        return false;
    if (definition.spatial && definition.geometryType == WkbType::Unknown) {
        if (error)
            *error = QStringLiteral("请选择几何类型");
        return false;
    }
    for (const TableFieldDefinition &field : definition.fields) {
        if (!validIdentifier(field.name, error))
            return false;
    }

    const QString key = providerKeyOf(uri);
    const bool sqlite = key == QLatin1String("sqlite");
    const bool postgres = isPostgresKey(key);
    if (!sqlite && !postgres) {
        if (error)
            *error = QStringLiteral("不支持的数据库类型：%1").arg(key);
        return false;
    }

    auto session = SqlSession::open(uri, error);
    if (!session)
        return false;

    // ---- 建表 ----
    QStringList columns;
    columns.append(sqlite ? QStringLiteral("\"id\" INTEGER PRIMARY KEY AUTOINCREMENT")
                          : QStringLiteral("\"id\" serial PRIMARY KEY"));
    for (const TableFieldDefinition &field : definition.fields) {
        columns.append(quoteDouble(field.name) + QLatin1Char(' ')
                       + (sqlite ? sqliteTypeName(field.type)
                                 : postgresTypeName(field.type)));
    }
    // SQLite 的空间表不在这里写几何列：几何列由后面的 AddGeometryColumn 追加，
    // 它会同时建列并登记 geometry_columns；两处都建会报 duplicate column name。
    if (definition.spatial && !sqlite) {
        const QString geometryType = wkbTypeName(definition.geometryType);
        columns.append(quoteDouble(definition.geometryColumn)
                       + (definition.srid > 0
                              ? QStringLiteral(" geometry(%1, %2)")
                                    .arg(geometryType).arg(definition.srid)
                              : QStringLiteral(" geometry")));
    }

    QString tableName = quoteDouble(definition.name);
    if (postgres && !definition.schema.trimmed().isEmpty()) {
        if (!validIdentifier(definition.schema, error))
            return false;
        tableName = quoteDouble(definition.schema) + QLatin1Char('.') + tableName;
    }

    QString statement = QStringLiteral("CREATE TABLE %1 (%2)")
                            .arg(tableName, columns.join(QStringLiteral(", ")));
    if (!session->execute(statement, nullptr, error))
        return false;

    if (!definition.spatial || !sqlite)
        return true;

    // ---- SQLite：SpatiaLite 几何元数据 ----
#ifdef OSM_WB_HAVE_SQLITE
    auto *sqliteSession = dynamic_cast<SqliteSession *>(session.get());
    if (sqliteSession && !sqliteSession->hasSpatialite()) {
        if (error) {
            *error = QStringLiteral(
                "表已创建，但未加载 mod_spatialite，无法登记几何列"
                "（可设置 OSM_SPATIALITE_ROOT 指向 mod_spatialite.dll 所在目录）");
        }
        return false;
    }
#endif

    QString metadataError;
    SqlResultSet probe;
    if (!session->execute(QStringLiteral("SELECT 1 FROM sqlite_master "
                                         "WHERE name = 'geometry_columns' COLLATE NOCASE LIMIT 1"),
                          &probe, &metadataError)) {
        if (error)
            *error = metadataError;
        return false;
    }
    if (probe.rows.isEmpty()) {
        if (!session->execute(QStringLiteral("SELECT InitSpatialMetadata(1)"), nullptr, error))
            return false;
    }

    const auto literal = [](const QString &value) -> QString {
        QString escaped = value;
        escaped.replace(QLatin1Char('\''), QStringLiteral("''"));
        return QLatin1Char('\'') + escaped + QLatin1Char('\'');
    };
    const QString addGeometry = QStringLiteral(
        "SELECT AddGeometryColumn(%1, %2, %3, %4, 'XY')")
        .arg(literal(definition.name), literal(definition.geometryColumn))
        .arg(definition.srid > 0 ? definition.srid : -1)
        .arg(literal(wkbTypeName(definition.geometryType).toUpper()));
    if (!session->execute(addGeometry, nullptr, error))
        return false;
    return true;
}

} // namespace core
