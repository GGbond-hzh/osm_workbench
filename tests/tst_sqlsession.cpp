// ============================================================================
// tst_sqlsession.cpp —— SqlSession / splitSqlStatements / createTable 的单元测试
//
// 覆盖：
//   · 脚本拆分状态机（分号、引号、注释、$$ 美元引用）
//   · 字段类型显示名与解析的双向一致
//   · SQLite 会话执行查询 / 非查询、错误上报、脚本遇错即停
//   · 建表（属性表必然可用；空间表需要 mod_spatialite，缺失时 QSKIP）
// 依赖：本地 sqlite3 + 运行期可用的 mod_spatialite（没有就跳过对应用例）。
// ============================================================================

#include "io/provider/DataSourceURI.h"
#include "io/provider/SqlSession.h"
#include "support/spatialitefixture.h"

#include <QFile>
#include <QTemporaryDir>
#include <QtTest>

#include <memory>

using namespace core;

namespace {

/** 建一个 0 字节的 .sqlite 文件：SQLite 会把它当成合法的空库。 */
bool createEmptyDatabase(const QString &path, QString *error = nullptr)
{
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly)) {
        if (error)
            *error = QStringLiteral("无法创建文件：%1").arg(path);
        return false;
    }
    file.close();
    return true;
}

DataSourceURI sqliteUri(const QString &path)
{
    DataSourceURI uri;
    uri.setProviderKey(QStringLiteral("sqlite"));
    uri.setPath(path);
    return uri;
}

} // namespace

class TestSqlSession : public QObject
{
    Q_OBJECT

private slots:
    void splitsPlainStatements();
    void keepsSemicolonsInsideQuotes();
    void dropsComments();
    void splitsDollarQuotedBody();
    void fieldTypeRoundTrip();
    void executesQueriesOnSqlite();
    void reportsSqlErrors();
    void stopsScriptAtFirstFailure();
    void rejectsBadTableDefinition();
    void createsAttributeTable();
    void createsSpatialTable();

private:
    QTemporaryDir mTempDir;
    QString mProbeError;
};

void TestSqlSession::splitsPlainStatements()
{
    QCOMPARE(splitSqlStatements(QStringLiteral("SELECT 1; SELECT 2;")),
             (QStringList{QStringLiteral("SELECT 1"), QStringLiteral("SELECT 2")}));
    // 没有结尾分号的最后一条也要保留
    QCOMPARE(splitSqlStatements(QStringLiteral("SELECT 1; SELECT 2")),
             (QStringList{QStringLiteral("SELECT 1"), QStringLiteral("SELECT 2")}));
    // 空脚本 / 只有分隔符与空白：不留空语句
    QVERIFY(splitSqlStatements(QString()).isEmpty());
    QVERIFY(splitSqlStatements(QStringLiteral("  ;  ;\n")).isEmpty());
}

void TestSqlSession::keepsSemicolonsInsideQuotes()
{
    const QString script = QStringLiteral(
        "INSERT INTO t VALUES ('a;b'); SELECT \"x;y\" FROM t; SELECT `p;q`;");
    const QStringList statements = splitSqlStatements(script);
    QCOMPARE(statements.size(), 3);
    QVERIFY(statements.at(0).contains(QStringLiteral("'a;b'")));
    QVERIFY(statements.at(1).contains(QStringLiteral("\"x;y\"")));
    QVERIFY(statements.at(2).contains(QStringLiteral("`p;q`")));
}

void TestSqlSession::dropsComments()
{
    const QString script = QStringLiteral(
        "-- 头部注释；带分号\n"
        "SELECT 1; /* 块注释 ; 也不能切断 */ SELECT 2;");
    const QStringList statements = splitSqlStatements(script);
    QCOMPARE(statements.size(), 2);
    QVERIFY(!statements.at(0).contains(QStringLiteral("头部注释")));
    QCOMPARE(statements.at(1), QStringLiteral("SELECT 2"));
}

void TestSqlSession::splitsDollarQuotedBody()
{
    const QString script = QStringLiteral(
        "CREATE FUNCTION f() RETURNS int AS $$ SELECT 1; $$ LANGUAGE sql; SELECT 2;");
    const QStringList statements = splitSqlStatements(script);
    QCOMPARE(statements.size(), 2);
    QVERIFY(statements.at(0).contains(QStringLiteral("$$ SELECT 1; $$")));
    QCOMPARE(statements.at(1), QStringLiteral("SELECT 2"));
}

void TestSqlSession::fieldTypeRoundTrip()
{
    const SqlFieldType types[] = {SqlFieldType::Text, SqlFieldType::Integer,
                                  SqlFieldType::Real, SqlFieldType::Boolean,
                                  SqlFieldType::Date};
    for (SqlFieldType type : types) {
        SqlFieldType parsed = SqlFieldType::Text;
        QVERIFY(sqlFieldTypeFromName(sqlFieldTypeName(type), &parsed));
        QCOMPARE(int(parsed), int(type));
    }

    // 英文名（大小写不敏感）同样可解析
    SqlFieldType ascii = SqlFieldType::Text;
    QVERIFY(sqlFieldTypeFromName(QStringLiteral("Boolean"), &ascii));
    QCOMPARE(int(ascii), int(SqlFieldType::Boolean));
    QVERIFY(!sqlFieldTypeFromName(QStringLiteral("blob"), &ascii));
}

void TestSqlSession::executesQueriesOnSqlite()
{
    QVERIFY(mTempDir.isValid());
    const QString path = mTempDir.filePath(QStringLiteral("session.sqlite"));
    QString error;
    QVERIFY2(createEmptyDatabase(path, &error), qPrintable(error));

    const auto session = SqlSession::open(sqliteUri(path), &error);
    QVERIFY2(session != nullptr, qPrintable(error));
    QVERIFY(session->isValid());
    QCOMPARE(session->providerKey(), QStringLiteral("sqlite"));

    QVector<SqlResultSet> results;
    QVERIFY2(executeScript(*session,
                           QStringLiteral("CREATE TABLE t (id INTEGER PRIMARY KEY, name TEXT);"
                                          "INSERT INTO t (name) VALUES ('甲'), ('乙');"
                                          "SELECT id, name FROM t ORDER BY id;"),
                           &results, &error),
             qPrintable(error));
    QCOMPARE(results.size(), 3);

    QVERIFY(!results.at(0).isQuery());
    QCOMPARE(results.at(0).affectedRows, qint64(0));   // CREATE TABLE 影响 0 行

    QVERIFY(!results.at(1).isQuery());
    QCOMPARE(results.at(1).affectedRows, qint64(2));   // 两条 INSERT

    const SqlResultSet &select = results.at(2);
    QVERIFY(select.isQuery());
    QCOMPARE(select.columns, (QStringList{QStringLiteral("id"), QStringLiteral("name")}));
    QCOMPARE(select.rows.size(), 2);
    QCOMPARE(select.rows.at(0).at(1).toString(), QStringLiteral("甲"));
    QVERIFY(!select.truncated);

    session->close();
    QVERIFY(!session->isValid());
}

void TestSqlSession::reportsSqlErrors()
{
    QVERIFY(mTempDir.isValid());
    const QString path = mTempDir.filePath(QStringLiteral("errors.sqlite"));
    QString error;
    QVERIFY2(createEmptyDatabase(path, &error), qPrintable(error));

    const auto session = SqlSession::open(sqliteUri(path), &error);
    QVERIFY2(session != nullptr, qPrintable(error));

    error.clear();
    SqlResultSet result;
    QVERIFY(!session->execute(QStringLiteral("SELECT * FROM missing_table"), &result, &error));
    QVERIFY(!error.isEmpty());
    QVERIFY(error.contains(QStringLiteral("missing_table"), Qt::CaseInsensitive));

    // 打开不存在的库要给出可读原因，而不是抛异常
    error.clear();
    const auto missing = SqlSession::open(
        sqliteUri(mTempDir.filePath(QStringLiteral("nope.sqlite"))), &error);
    QVERIFY(missing == nullptr);
    QVERIFY(error.contains(QStringLiteral("不存在")));
}

void TestSqlSession::stopsScriptAtFirstFailure()
{
    QVERIFY(mTempDir.isValid());
    const QString path = mTempDir.filePath(QStringLiteral("script.sqlite"));
    QString error;
    QVERIFY2(createEmptyDatabase(path, &error), qPrintable(error));

    const auto session = SqlSession::open(sqliteUri(path), &error);
    QVERIFY2(session != nullptr, qPrintable(error));

    QVector<SqlResultSet> results;
    error.clear();
    QVERIFY(!executeScript(*session,
                           QStringLiteral("CREATE TABLE t (id INTEGER PRIMARY KEY);"
                                          "SELECT * FROM t_missing;"
                                          "DROP TABLE t;"),
                           &results, &error));
    QVERIFY(results.size() == 1);   // 第一条已经成功执行并保留
    QVERIFY(error.contains(QStringLiteral("第 2 条语句")));
}

void TestSqlSession::rejectsBadTableDefinition()
{
    QVERIFY(mTempDir.isValid());
    const QString path = mTempDir.filePath(QStringLiteral("create.sqlite"));
    QString error;
    QVERIFY2(createEmptyDatabase(path, &error), qPrintable(error));

    TableDefinition definition;
    definition.name = QStringLiteral("bad name");   // 含空格
    definition.spatial = false;
    error.clear();
    QVERIFY(!createTable(sqliteUri(path), definition, &error));
    QVERIFY(!error.isEmpty());

    // 空间表必须给出几何类型
    TableDefinition spatial;
    spatial.name = QStringLiteral("poi");
    spatial.spatial = true;
    spatial.geometryType = WkbType::Unknown;
    error.clear();
    QVERIFY(!createTable(sqliteUri(path), spatial, &error));
    QVERIFY(error.contains(QStringLiteral("几何类型")));
}

void TestSqlSession::createsAttributeTable()
{
    QVERIFY(mTempDir.isValid());
    const QString path = mTempDir.filePath(QStringLiteral("attribute.sqlite"));
    QString error;
    QVERIFY2(createEmptyDatabase(path, &error), qPrintable(error));

    TableDefinition definition;
    definition.name = QStringLiteral("notes");
    definition.spatial = false;
    definition.fields = {{QStringLiteral("title"), SqlFieldType::Text},
                         {QStringLiteral("amount"), SqlFieldType::Integer}};
    QVERIFY2(createTable(sqliteUri(path), definition, &error), qPrintable(error));

    const auto session = SqlSession::open(sqliteUri(path), &error);
    QVERIFY2(session != nullptr, qPrintable(error));

    SqlResultSet columns;
    QVERIFY2(session->execute(QStringLiteral("PRAGMA table_info(\"notes\")"), &columns, &error),
             qPrintable(error));
    QStringList names;
    for (const auto &row : columns.rows)
        names.append(row.at(1).toString());
    QCOMPARE(names, (QStringList{QStringLiteral("id"), QStringLiteral("title"),
                                 QStringLiteral("amount")}));

    // 主键固定叫 id
    QVERIFY2(session->execute(QStringLiteral("SELECT id FROM notes"), nullptr, &error),
             qPrintable(error));

    // 同名的第二张表应失败（错误来自数据库原文）
    error.clear();
    QVERIFY(!createTable(sqliteUri(path), definition, &error));
    QVERIFY(!error.isEmpty());
}

void TestSqlSession::createsSpatialTable()
{
    if (!test_support::probeSpatialite(&mProbeError))
        QSKIP(qPrintable(mProbeError));

    QVERIFY(mTempDir.isValid());
    const QString path = mTempDir.filePath(QStringLiteral("spatial.sqlite"));
    QString error;
    QVERIFY2(createEmptyDatabase(path, &error), qPrintable(error));

    TableDefinition definition;
    definition.name = QStringLiteral("poi");
    definition.spatial = true;
    definition.geometryType = WkbType::Point;
    definition.srid = 4326;
    definition.geometryColumn = QStringLiteral("geom");
    definition.fields = {{QStringLiteral("name"), SqlFieldType::Text}};
    QVERIFY2(createTable(sqliteUri(path), definition, &error), qPrintable(error));

    const auto session = SqlSession::open(sqliteUri(path), &error);
    QVERIFY2(session != nullptr, qPrintable(error));
    SqlResultSet registered;
    QVERIFY2(session->execute(QStringLiteral(
                 "SELECT f_table_name, f_geometry_column, srid FROM geometry_columns"),
                 &registered, &error),
             qPrintable(error));
    QCOMPARE(registered.rows.size(), 1);
    QCOMPARE(registered.rows.at(0).at(0).toString(), QStringLiteral("poi"));
    QCOMPARE(registered.rows.at(0).at(1).toString(), QStringLiteral("geom"));
    QCOMPARE(registered.rows.at(0).at(2).toInt(), 4326);
}

QTEST_GUILESS_MAIN(TestSqlSession)

#include "tst_sqlsession.moc"
