// ============================================================================
// tst_postgresprovider.cpp —— PostgresDataProvider 集成测试
// 依赖：PostgreSQL + PostGIS，以及真实的 QPSQL 驱动/libpq。
// 开关：环境变量 OSM_TEST_PG_URI（如 postgresql://user:pass@localhost:5432/db）
//       未设置时整组 QSKIP；设置后连接/建 schema 失败会直接判失败。
// 夹具：每个用例建独立的临时 schema（用例结束/类结束 DROP SCHEMA CASCADE），
//       包含 roads（bigint identity 主键 + LineString）、custom（gid 主键 +
//       Point 几何列）、plain（无空间列）三张表。
// ============================================================================

#include "io/provider/DataSourceURI.h"
#include "io/provider/DataProviderRegistry.h"
#include "io/provider/PostgresDataProvider.h"

#include <QtCore/qdatetime.h>
#include <QtCore/qurl.h>
#include <QtSql/QSqlDatabase>
#include <QtSql/QSqlError>
#include <QtSql/QSqlQuery>
#include <QtTest>

#include <utility>

using namespace core;

namespace {

Geometry line(double x1, double y1, double x2, double y2)
{
    return Geometry::fromWkt(QStringLiteral("LINESTRING (%1 %2, %3 %4)")
                                 .arg(x1).arg(y1).arg(x2).arg(y2));
}

QString quoteIdentifier(const QString &name)
{
    QString escaped = name;
    escaped.replace(QLatin1Char('"'), QStringLiteral("\"\""));
    return QLatin1Char('"') + escaped + QLatin1Char('"');
}

} // namespace

class TestPostgresProvider : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase();
    void cleanupTestCase();

    void openAndMetadata();
    void iterate();
    void iteratorOutlivesProviderClose();
    void filters();
    void crudAndPersistence();
    void batchIsAtomic();
    void transactions();
    void emptyGeometry();
    void customKeyAndGeometryColumn();
    void registry();

    void errorPaths();

private:
    /** OSM_TEST_PG_URI 未设置时 QSKIP 并返回 false；调用方须立即 return。 */
    bool requireAvailable();
    QString createFixture(const QString &name);
    DataSourceURI makeUri(const QString &schema, const QString &layer,
                          const QHash<QString, QString> &params = {}) const;
    QSqlDatabase adminDatabase() const;
    bool execAdmin(const QString &sql, QString *error);
    void dropSchema(const QString &schema);

    QString mBaseUri;
    QString mAdminConnection;
    QStringList mSchemas;
    int mFixtureCounter = 0;
    bool mAvailable = false;
    QString mUnavailableReason;
    QString mFixtureError;
};

void TestPostgresProvider::initTestCase()
{
    mBaseUri = qEnvironmentVariable("OSM_TEST_PG_URI").trimmed();
    if (mBaseUri.isEmpty()) {
        mUnavailableReason = QStringLiteral(
            "未设置 OSM_TEST_PG_URI，PostgreSQL 集成用例跳过");
        return;
    }

    QVERIFY2(QSqlDatabase::isDriverAvailable(QStringLiteral("QPSQL")),
             "QPSQL 驱动不可用：请检查 Qt sqldrivers/qsqlpsql.dll 与 libpq.dll 是否在 PATH 中");

    const DataSourceURI base(mBaseUri);
    QVERIFY2(base.isValid(), "OSM_TEST_PG_URI 不是合法的数据源 URI");

    const QUrl url = base.url();
    QString databaseName = url.path();
    if (databaseName.startsWith(QLatin1Char('/')))
        databaseName.remove(0, 1);
    QVERIFY2(!databaseName.isEmpty(), "OSM_TEST_PG_URI 缺少数据库名");

    QString userName = url.userName(QUrl::FullyDecoded);
    if (userName.isNull())
        userName = url.userName();
    QString password = url.password(QUrl::FullyDecoded);
    if (password.isNull())
        password = url.password();

    mAdminConnection = QStringLiteral("osm_wb_pg_test_%1")
                           .arg(QCoreApplication::applicationPid());

    bool opened = false;
    QString openError;
    {
        QSqlDatabase db = QSqlDatabase::addDatabase(QStringLiteral("QPSQL"),
                                                    mAdminConnection);
        db.setHostName(url.host(QUrl::FullyDecoded));
        db.setPort(url.port(5432));
        db.setDatabaseName(databaseName);
        if (!userName.isEmpty())
            db.setUserName(userName);
        if (!password.isEmpty())
            db.setPassword(password);
        db.setConnectOptions(QStringLiteral("connect_timeout=5"));
        opened = db.open();
        if (!opened)
            openError = db.lastError().text();
    }
    if (!opened) {
        const QString connectionName = mAdminConnection;
        mAdminConnection.clear();
        QSqlDatabase::removeDatabase(connectionName);
    }
    QVERIFY2(opened, qPrintable(QStringLiteral("无法连接 PostgreSQL: %1").arg(openError)));

    QSqlQuery query(adminDatabase());
    QVERIFY2(query.exec(QStringLiteral("SELECT postgis_version()")),
             qPrintable(QStringLiteral("PostGIS 不可用: %1")
                            .arg(query.lastError().text())));

    mAvailable = true;
}

void TestPostgresProvider::cleanupTestCase()
{
    for (const QString &schema : std::as_const(mSchemas))
        dropSchema(schema);
    mSchemas.clear();

    if (!mAdminConnection.isEmpty()) {
        {
            QSqlDatabase db = QSqlDatabase::database(mAdminConnection, false);
            if (db.isValid())
                db.close();
        }
        QSqlDatabase::removeDatabase(mAdminConnection);
        mAdminConnection.clear();
    }
}

bool TestPostgresProvider::requireAvailable()
{
    if (mAvailable)
        return true;
    QTest::qSkip(qPrintable(mUnavailableReason), __FILE__, __LINE__);
    return false;
}

QSqlDatabase TestPostgresProvider::adminDatabase() const
{
    return QSqlDatabase::database(mAdminConnection, false);
}

bool TestPostgresProvider::execAdmin(const QString &sql, QString *error)
{
    QSqlQuery query(adminDatabase());
    if (query.exec(sql))
        return true;
    if (error)
        *error = QStringLiteral("%1: %2").arg(sql, query.lastError().text());
    return false;
}

void TestPostgresProvider::dropSchema(const QString &schema)
{
    QString ignored;
    execAdmin(QStringLiteral("DROP SCHEMA IF EXISTS %1 CASCADE")
                  .arg(quoteIdentifier(schema)),
              &ignored);
}

QString TestPostgresProvider::createFixture(const QString &name)
{
    mFixtureError.clear();
    const QString schema = QStringLiteral("osm_wb_%1_%2_%3")
                               .arg(QCoreApplication::applicationPid())
                               .arg(++mFixtureCounter)
                               .arg(name);

    QString error;
    if (!execAdmin(QStringLiteral("CREATE SCHEMA %1").arg(quoteIdentifier(schema)),
                   &error)) {
        mFixtureError = error;
        return QString();
    }
    mSchemas.append(schema);

    const QString prefix = schema + QLatin1Char('.');
    const QStringList statements{
        QStringLiteral("CREATE TABLE %1roads ("
                       "id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY, "
                       "name text, lanes integer CHECK (lanes >= 0), built timestamp, "
                       "geom geometry(LineString, 4326))")
            .arg(prefix),
        QStringLiteral("INSERT INTO %1roads (name, lanes, built, geom) VALUES "
                       "('Main', 2, '2024-01-02 03:04:05', "
                       " ST_GeomFromText('LINESTRING(0 0, 1 1)', 4326)), "
                       "('Side', 1, NULL, "
                       " ST_GeomFromText('LINESTRING(10 10, 11 11)', 4326)), "
                       "('NoGeom', 0, NULL, NULL)")
            .arg(prefix),
        QStringLiteral("CREATE TABLE %1custom ("
                       "gid integer GENERATED BY DEFAULT AS IDENTITY PRIMARY KEY, "
                       "label varchar(20), shape geometry(Point, 4326))")
            .arg(prefix),
        QStringLiteral("CREATE TABLE %1plain ("
                       "id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY, value text)")
            .arg(prefix),
    };

    for (const QString &sql : statements) {
        if (!execAdmin(sql, &error)) {
            mFixtureError = error;
            mSchemas.removeAll(schema);
            dropSchema(schema);
            return QString();
        }
    }
    return schema;
}

DataSourceURI TestPostgresProvider::makeUri(const QString &schema,
                                            const QString &layer,
                                            const QHash<QString, QString> &params) const
{
    DataSourceURI uri(mBaseUri);
    uri.setParam(QStringLiteral("layer"), layer);
    uri.setParam(QStringLiteral("schema"), schema);
    for (auto it = params.constBegin(); it != params.constEnd(); ++it)
        uri.setParam(it.key(), it.value());
    return uri;
}

// ---- 用例 ----

void TestPostgresProvider::openAndMetadata()
{
    if (!requireAvailable())
        return;
    const QString schema = createFixture(QStringLiteral("metadata"));
    QVERIFY2(!schema.isEmpty(), qPrintable(mFixtureError));

    QString error;
    auto provider = PostgresDataProvider::fromUri(makeUri(schema, QStringLiteral("roads")),
                                                  &error);
    QVERIFY2(provider, qPrintable(error));
    QVERIFY(provider->isValid());
    QCOMPARE(provider->name(), QStringLiteral("postgresql"));
    QCOMPARE(provider->fields().count(), 3);
    QCOMPARE(provider->fields().at(0).name(), QStringLiteral("name"));
    QCOMPARE(provider->fields().at(0).type(), FieldType::String);
    QCOMPARE(provider->fields().at(1).name(), QStringLiteral("lanes"));
    QCOMPARE(provider->fields().at(1).type(), FieldType::Int32);
    QCOMPARE(provider->fields().at(2).name(), QStringLiteral("built"));
    QCOMPARE(provider->fields().at(2).type(), FieldType::DateTime);
    QCOMPARE(provider->crs().authId(), QStringLiteral("EPSG:4326"));
    QCOMPARE(provider->wkbType(), WkbType::LineString);
    QCOMPARE(provider->featureCount(), qint64(3));
    QVERIFY(provider->capabilities().testFlag(DataProviderCapability::Transactions));
    QVERIFY(provider->capabilities().testFlag(DataProviderCapability::SpatialFilter));

    const QRectF box = provider->extent();
    QCOMPARE(box.left(), 0.0);
    QCOMPARE(box.top(), 0.0);
    QCOMPARE(box.right(), 11.0);
    QCOMPARE(box.bottom(), 11.0);
}

void TestPostgresProvider::iterate()
{
    if (!requireAvailable())
        return;
    const QString schema = createFixture(QStringLiteral("iterate"));
    QVERIFY2(!schema.isEmpty(), qPrintable(mFixtureError));

    QString error;
    auto provider = PostgresDataProvider::fromUri(makeUri(schema, QStringLiteral("roads")),
                                                  &error);
    QVERIFY2(provider, qPrintable(error));

    QHash<qint64, Feature> features;
    FeatureIterator it = provider->getFeatures();
    Feature f;
    while (it.nextFeature(f))
        features.insert(f.id().value(), f);
    QVERIFY(it.lastError().isEmpty());   // 正常结束
    QCOMPARE(features.size(), 3);

    const Feature main = features.value(1);
    QCOMPARE(main.attribute(0).toString(), QStringLiteral("Main"));
    QCOMPARE(main.attribute(1).toInt(), 2);
    QVERIFY(main.attribute(2).toDateTime().isValid());
    QCOMPARE(main.attribute(2).toDateTime().date(), QDate(2024, 1, 2));
    QCOMPARE(main.attribute(2).toDateTime().time(), QTime(3, 4, 5));
    QVERIFY(!main.geometry().isNull());

    const Feature side = features.value(2);
    QVERIFY(!side.attribute(2).isValid());   // SQL NULL

    const Feature noGeom = features.value(3);
    QVERIFY(noGeom.geometry().isNull());
}

// 回归：迭代器比 provider->close() 活得久时不能崩。
// QSqlQuery 内部保存 QSqlDriver 裸指针，close() 里的 removeDatabase() 若在查询
// 还活着时执行，查询析构就会访问已释放的驱动——线上表现为「导入完成即闪退，
// 故障模块 Qt6Sql.dll、异常码 0xC0000005」。close() 现在会等到最后一个迭代器
// 销毁后才真正移除连接。
void TestPostgresProvider::iteratorOutlivesProviderClose()
{
    if (!requireAvailable())
        return;
    const QString schema = createFixture(QStringLiteral("closeorder"));
    QVERIFY2(!schema.isEmpty(), qPrintable(mFixtureError));

    QString error;
    auto provider = PostgresDataProvider::fromUri(makeUri(schema, QStringLiteral("roads")),
                                                  &error);
    QVERIFY2(provider, qPrintable(error));

    {
        FeatureIterator it = provider->getFeatures();
        Feature f;
        int count = 0;
        while (it.nextFeature(f))
            ++count;
        QCOMPARE(count, 3);
        provider->close();
        QVERIFY(!provider->isValid());
        // 关键：迭代器在 close() 之后才析构
    }

    // 关闭后重新打开同一张表必须正常（连接名不能残留、也不能互相干扰）
    auto reopened = PostgresDataProvider::fromUri(makeUri(schema, QStringLiteral("roads")),
                                                  &error);
    QVERIFY2(reopened, qPrintable(error));
    FeatureIterator again = reopened->getFeatures();
    Feature f;
    QVERIFY(again.nextFeature(f));
    QVERIFY(again.lastError().isEmpty());
    again.close();
}

void TestPostgresProvider::filters()
{
    if (!requireAvailable())
        return;
    const QString schema = createFixture(QStringLiteral("filters"));
    QVERIFY2(!schema.isEmpty(), qPrintable(mFixtureError));

    QString error;
    auto provider = PostgresDataProvider::fromUri(makeUri(schema, QStringLiteral("roads")),
                                                  &error);
    QVERIFY2(provider, qPrintable(error));

    const auto firstId = [](DataProvider *p, const FeatureRequest &request,
                            Feature *feature) {
        FeatureIterator it = p->getFeatures(request);
        return it.nextFeature(*feature);
    };

    FeatureRequest request;
    request.setFilterFids({FeatureId(2)});
    Feature f;
    QVERIFY(firstId(provider.get(), request, &f));
    QCOMPARE(f.id(), FeatureId(2));

    request = FeatureRequest();
    request.setFilterRect(QRectF(9, 9, 3, 3));
    QVERIFY(firstId(provider.get(), request, &f));
    QCOMPARE(f.id(), FeatureId(2));

    request = FeatureRequest();
    request.setLimit(2);
    FeatureIterator limited = provider->getFeatures(request);
    int count = 0;
    while (limited.nextFeature(f))
        ++count;
    QCOMPARE(count, 2);

    request = FeatureRequest();
    request.setLimit(0);
    FeatureIterator none = provider->getFeatures(request);
    Feature unused;
    QVERIFY(!none.nextFeature(unused));

    request = FeatureRequest();
    request.setFilterFids({FeatureId(1)});
    request.setNoGeometry(true);
    QVERIFY(firstId(provider.get(), request, &f));
    QVERIFY(!f.hasGeometry());
    QCOMPARE(f.attribute(0).toString(), QStringLiteral("Main"));

    request = FeatureRequest();
    request.setFilterFids({FeatureId(1)});
    request.setSubsetOfAttributes({1});
    QVERIFY(firstId(provider.get(), request, &f));
    QVERIFY(!f.attribute(0).isValid());
    QCOMPARE(f.attribute(1).toInt(), 2);
    QVERIFY(!f.attribute(2).isValid());
}

void TestPostgresProvider::crudAndPersistence()
{
    if (!requireAvailable())
        return;
    const QString schema = createFixture(QStringLiteral("crud"));
    QVERIFY2(!schema.isEmpty(), qPrintable(mFixtureError));

    QString error;
    {
        auto provider = PostgresDataProvider::fromUri(
            makeUri(schema, QStringLiteral("roads")), &error);
        QVERIFY2(provider, qPrintable(error));

        Feature added;
        added.setAttributes({QStringLiteral("New"), 3,
                             QDateTime(QDate(2024, 5, 6), QTime(7, 8, 9))});
        added.setGeometry(line(2, 2, 3, 3));
        Feature nullGeom;
        nullGeom.setAttributes({QStringLiteral("NullGeom"), 4, QVariant()});

        QVector<Feature> batch{added, nullGeom};
        QVERIFY2(provider->addFeatures(batch), qPrintable(provider->lastError()));
        QCOMPARE(batch.at(0).id(), FeatureId(4));   // identity 从 1 递增
        QCOMPARE(batch.at(1).id(), FeatureId(5));
        QCOMPARE(provider->featureCount(), qint64(5));

        QHash<FeatureId, QHash<int, QVariant>> changes;
        changes.insert(FeatureId(4), {{0, QStringLiteral("Updated")}});
        QVERIFY2(provider->changeAttributeValues(changes),
                 qPrintable(provider->lastError()));

        QHash<FeatureId, Geometry> geometries;
        geometries.insert(FeatureId(4), line(5, 5, 6, 6));
        QVERIFY2(provider->changeGeometryValues(geometries),
                 qPrintable(provider->lastError()));

        QVERIFY2(provider->deleteFeatures({FeatureId(5)}),
                 qPrintable(provider->lastError()));
        QCOMPARE(provider->featureCount(), qint64(4));

        FeatureRequest request;
        request.setFilterFids({FeatureId(4)});
        FeatureIterator it = provider->getFeatures(request);
        Feature f;
        QVERIFY(it.nextFeature(f));
        QCOMPARE(f.attribute(0).toString(), QStringLiteral("Updated"));
        QCOMPARE(f.attribute(1).toInt(), 3);
        QVERIFY(f.attribute(2).toDateTime().isValid());
        QCOMPARE(f.attribute(2).toDateTime(), QDateTime(QDate(2024, 5, 6), QTime(7, 8, 9)));
        QVERIFY(f.geometry().equals(line(5, 5, 6, 6)));
    }

    // 关闭后重新打开：改动已持久化
    auto reopened = PostgresDataProvider::fromUri(
        makeUri(schema, QStringLiteral("roads")), &error);
    QVERIFY2(reopened, qPrintable(error));
    QCOMPARE(reopened->featureCount(), qint64(4));

    FeatureRequest request;
    request.setFilterFids({FeatureId(4)});
    FeatureIterator it = reopened->getFeatures(request);
    Feature f;
    QVERIFY(it.nextFeature(f));
    QCOMPARE(f.attribute(0).toString(), QStringLiteral("Updated"));
}

void TestPostgresProvider::batchIsAtomic()
{
    if (!requireAvailable())
        return;
    const QString schema = createFixture(QStringLiteral("atomic"));
    QVERIFY2(!schema.isEmpty(), qPrintable(mFixtureError));

    QString error;
    auto provider = PostgresDataProvider::fromUri(
        makeUri(schema, QStringLiteral("roads")), &error);
    QVERIFY2(provider, qPrintable(error));

    // 未知 fid：整批不做
    QHash<FeatureId, QHash<int, QVariant>> changes;
    changes.insert(FeatureId(1), {{0, QStringLiteral("Changed")}});
    changes.insert(FeatureId(999), {{0, QStringLiteral("Ghost")}});
    QVERIFY(!provider->changeAttributeValues(changes));
    QVERIFY(!provider->lastError().isEmpty());

    {
        FeatureRequest request;
        request.setFilterFids({FeatureId(1)});
        FeatureIterator it = provider->getFeatures(request);
        Feature f;
        QVERIFY(it.nextFeature(f));
        QCOMPARE(f.attribute(0).toString(), QStringLiteral("Main"));
    }

    // 未知 fid：整批不删
    QVERIFY(!provider->deleteFeatures({FeatureId(1), FeatureId(999)}));
    QCOMPARE(provider->featureCount(), qint64(3));

    // 属性类型错误：整批不写
    changes.clear();
    changes.insert(FeatureId(1), {{1, QStringLiteral("not-a-number")}});
    QVERIFY(!provider->changeAttributeValues(changes));
    QCOMPARE(provider->featureCount(), qint64(3));

    // 数据库约束失败：自动事务回滚，不留半批数据
    Feature ok;
    ok.setAttributes({QStringLiteral("OK"), 5, QVariant()});
    Feature bad;
    bad.setAttributes({QStringLiteral("Bad"), -1, QVariant()});
    QVector<Feature> batch{ok, bad};
    QVERIFY(!provider->addFeatures(batch));
    QVERIFY(!provider->lastError().isEmpty());
    QCOMPARE(provider->featureCount(), qint64(3));
}

void TestPostgresProvider::transactions()
{
    if (!requireAvailable())
        return;
    const QString schema = createFixture(QStringLiteral("transactions"));
    QVERIFY2(!schema.isEmpty(), qPrintable(mFixtureError));

    QString error;
    auto provider = PostgresDataProvider::fromUri(
        makeUri(schema, QStringLiteral("roads")), &error);
    QVERIFY2(provider, qPrintable(error));

    Feature extra;
    extra.setAttributes({QStringLiteral("Rollback"), 9, QVariant()});

    QVERIFY(provider->beginTransaction());
    QVERIFY(provider->inTransaction());
    QVERIFY(!provider->beginTransaction());   // 嵌套拒绝
    QVector<Feature> rollbackBatch{extra};
    QVERIFY(provider->addFeatures(rollbackBatch));
    QCOMPARE(provider->featureCount(), qint64(4));
    QVERIFY(provider->rollbackTransaction());
    QVERIFY(!provider->inTransaction());
    QCOMPARE(provider->featureCount(), qint64(3));

    // 外层事务中一批失败只回滚到 SAVEPOINT，后续写入仍可提交
    QVERIFY(provider->beginTransaction());
    Feature bad;
    bad.setAttributes({QStringLiteral("Bad"), -1, QVariant()});
    QVector<Feature> badBatch{bad};
    QVERIFY(!provider->addFeatures(badBatch));
    QVERIFY(provider->inTransaction());
    Feature good;
    good.setAttributes({QStringLiteral("Good"), 2, QVariant()});
    QVector<Feature> goodBatch{good};
    QVERIFY2(provider->addFeatures(goodBatch), qPrintable(provider->lastError()));
    QVERIFY(provider->commitTransaction());
    QCOMPARE(provider->featureCount(), qint64(4));

    QVERIFY(!provider->commitTransaction());
    QVERIFY(!provider->rollbackTransaction());
}

void TestPostgresProvider::emptyGeometry()
{
    if (!requireAvailable())
        return;
    const QString schema = createFixture(QStringLiteral("emptygeom"));
    QVERIFY2(!schema.isEmpty(), qPrintable(mFixtureError));

    QString error;
    auto provider = PostgresDataProvider::fromUri(
        makeUri(schema, QStringLiteral("roads")), &error);
    QVERIFY2(provider, qPrintable(error));

    const QRectF before = provider->extent();

    Feature f;
    f.setAttributes({QStringLiteral("Empty"), 1, QVariant()});
    f.setGeometry(Geometry());   // null 几何写 NULL
    QVector<Feature> batch{f};
    QVERIFY2(provider->addFeatures(batch), qPrintable(provider->lastError()));
    QCOMPARE(batch.at(0).id(), FeatureId(4));

    {
        FeatureRequest request;
        request.setFilterFids({FeatureId(4)});
        FeatureIterator it = provider->getFeatures(request);
        Feature out;
        QVERIFY(it.nextFeature(out));
        QVERIFY(out.geometry().isNull());
    }

    // 空间过滤不会把 NULL 几何选进来
    {
        FeatureRequest request;
        request.setFilterRect(QRectF(-100, -100, 400, 400));
        FeatureIterator it = provider->getFeatures(request);
        Feature out;
        while (it.nextFeature(out))
            QVERIFY(out.id() != FeatureId(4));
    }

    QCOMPARE(provider->extent(), before);   // 空几何不改变范围
}

void TestPostgresProvider::customKeyAndGeometryColumn()
{
    if (!requireAvailable())
        return;
    const QString schema = createFixture(QStringLiteral("customkey"));
    QVERIFY2(!schema.isEmpty(), qPrintable(mFixtureError));

    QString error;
    auto provider = PostgresDataProvider::fromUri(
        makeUri(schema, QStringLiteral("custom"),
                {{QStringLiteral("key"), QStringLiteral("gid")},
                 {QStringLiteral("geometry"), QStringLiteral("shape")}}),
        &error);
    QVERIFY2(provider, qPrintable(error));
    QCOMPARE(provider->fields().count(), 1);
    QCOMPARE(provider->fields().at(0).name(), QStringLiteral("label"));
    QCOMPARE(provider->fields().at(0).type(), FieldType::String);
    QCOMPARE(provider->fields().at(0).length(), 20);
    QCOMPARE(provider->wkbType(), WkbType::Point);
    QCOMPARE(provider->featureCount(), qint64(0));

    Feature point;
    point.setAttributes({QStringLiteral("A")});
    point.setGeometry(Geometry::fromWkt(QStringLiteral("POINT (1 2)")));
    QVector<Feature> batch{point};
    QVERIFY2(provider->addFeatures(batch), qPrintable(provider->lastError()));
    QCOMPARE(batch.at(0).id(), FeatureId(1));

    FeatureIterator it = provider->getFeatures();
    Feature out;
    QVERIFY(it.nextFeature(out));
    QCOMPARE(out.id(), FeatureId(1));
    QCOMPARE(out.attribute(0).toString(), QStringLiteral("A"));
    QVERIFY(out.geometry().equals(Geometry::fromWkt(QStringLiteral("POINT (1 2)"))));
}

void TestPostgresProvider::registry()
{
    if (!requireAvailable())
        return;
    const QString schema = createFixture(QStringLiteral("registry"));
    QVERIFY2(!schema.isEmpty(), qPrintable(mFixtureError));

    QVERIFY(DataProviderRegistry::instance().contains(QStringLiteral("postgresql")));
    QVERIFY(DataProviderRegistry::instance().contains(QStringLiteral("postgres")));

    QString error;
    auto provider = DataProviderRegistry::instance().createProvider(
        makeUri(schema, QStringLiteral("roads")), &error);
    QVERIFY2(provider, qPrintable(error));
    QCOMPARE(provider->name(), QStringLiteral("postgresql"));
}

void TestPostgresProvider::errorPaths()
{
    if (!requireAvailable())
        return;
    const QString schema = createFixture(QStringLiteral("errors"));
    QVERIFY2(!schema.isEmpty(), qPrintable(mFixtureError));

    QString error;

    // 缺 layer
    QVERIFY(!PostgresDataProvider::fromUri(makeUri(schema, QString()), &error));
    QVERIFY(error.contains(QStringLiteral("layer")));

    // 表不存在
    error.clear();
    QVERIFY(!PostgresDataProvider::fromUri(
        makeUri(schema, QStringLiteral("no_such_table")), &error));
    QVERIFY(!error.isEmpty());

    // 非空间表
    error.clear();
    QVERIFY(!PostgresDataProvider::fromUri(
        makeUri(schema, QStringLiteral("plain")), &error));
    QVERIFY(!error.isEmpty());

    // 主键列不存在
    error.clear();
    QVERIFY(!PostgresDataProvider::fromUri(
        makeUri(schema, QStringLiteral("roads"),
                {{QStringLiteral("key"), QStringLiteral("nokey")}}),
        &error));
    QVERIFY(!error.isEmpty());

    // 指定几何列不存在
    error.clear();
    QVERIFY(!PostgresDataProvider::fromUri(
        makeUri(schema, QStringLiteral("roads"),
                {{QStringLiteral("geometry"), QStringLiteral("nogeom")}}),
        &error));
    QVERIFY(!error.isEmpty());

    // schema 不存在
    error.clear();
    QVERIFY(!PostgresDataProvider::fromUri(
        makeUri(QStringLiteral("no_such_schema"), QStringLiteral("roads")), &error));
    QVERIFY(!error.isEmpty());
}

QTEST_MAIN(TestPostgresProvider)
#include "tst_postgresprovider.moc"
