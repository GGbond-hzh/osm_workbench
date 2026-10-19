// ============================================================================
// tst_sqliteprovider.cpp —— SqliteDataProvider 集成测试
// 测试直接调用 sqlite3 C API 建临时 SpatiaLite 库（InitSpatialMetadata +
// AddGeometryColumn），覆盖：打开/元数据、迭代与过滤、CRUD、批量原子性、
// 事务、关闭重开持久化、空几何、错误路径、自定义 key/geometry 列。
// 运行期找不到 mod_spatialite 时整组 QSKIP（不影响其余测试）。
// ============================================================================

#include "io/provider/DataSourceURI.h"
#include "io/provider/DataProviderRegistry.h"
#include "io/provider/SqliteDataProvider.h"

#include <sqlite3.h>

#include <QtCore/qdatetime.h>
#include <QtCore/qdir.h>
#include <QtCore/qfile.h>
#include <QtCore/qfileinfo.h>
#include <QtTest>

using namespace core;

namespace {

QString spatialiteLocation()
{
    QString location = qEnvironmentVariable("OSM_SPATIALITE_ROOT");
    if (location.isEmpty())
        return QStringLiteral("mod_spatialite");   // 走 PATH
    const QFileInfo info(location);
    if (info.isDir())
        return QDir(location).filePath(QStringLiteral("mod_spatialite"));
    return location;
}

bool execSqlite(sqlite3 *db, const QString &sql, QString *error)
{
    char *rawError = nullptr;
    const int rc = sqlite3_exec(db, sql.toUtf8().constData(), nullptr, nullptr, &rawError);
    if (rc == SQLITE_OK) {
        sqlite3_free(rawError);
        return true;
    }
    if (error) {
        *error = QStringLiteral("%1: %2")
                     .arg(sql, rawError ? QString::fromUtf8(rawError)
                                        : QString::fromUtf8(sqlite3_errmsg(db)));
    }
    sqlite3_free(rawError);
    return false;
}

bool loadSpatialite(sqlite3 *db, QString *error)
{
    sqlite3_enable_load_extension(db, 1);
    char *rawError = nullptr;
    const QString location = spatialiteLocation();
    const int rc = sqlite3_load_extension(db, location.toUtf8().constData(),
                                          "sqlite3_modspatialite_init", &rawError);
    const QString detail = rawError ? QString::fromUtf8(rawError)
                                    : QString::fromUtf8(sqlite3_errmsg(db));
    sqlite3_free(rawError);
    sqlite3_enable_load_extension(db, 0);
    if (rc != SQLITE_OK) {
        if (error)
            *error = QStringLiteral("加载 %1 失败: %2").arg(location, detail);
        return false;
    }
    return true;
}

DataSourceURI makeUri(const QString &path, const QString &layer,
                      const QHash<QString, QString> &params = {})
{
    DataSourceURI uri;
    uri.setProviderKey(QStringLiteral("sqlite"));
    uri.setPath(path);
    uri.setParam(QStringLiteral("layer"), layer);
    for (auto it = params.constBegin(); it != params.constEnd(); ++it)
        uri.setParam(it.key(), it.value());
    return uri;
}

Geometry line(double x1, double y1, double x2, double y2)
{
    return Geometry::fromWkt(QStringLiteral("LINESTRING (%1 %2, %3 %4)")
                                 .arg(x1).arg(y1).arg(x2).arg(y2));
}

} // namespace

class TestSqliteProvider : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase();
    void cleanupTestCase();

    void openAndMetadata();
    void iterate();
    void filters();
    void crudAndPersistence();
    void batchIsAtomic();
    void transactions();
    void emptyGeometry();
    void customKeyAndGeometryColumn();
    void registry();

    void errorPaths();

private:
    QString createFixture(const QString &name);
    /** 扩展不可用时报 skip 并返回 false；调用方须立即 return。 */
    bool requireAvailable();

    QTemporaryDir mDir;
    bool mAvailable = false;
    QString mUnavailableReason;
    QString mFixtureError;
};

void TestSqliteProvider::initTestCase()
{
    QVERIFY(mDir.isValid());

#ifndef OSM_WB_HAVE_GEOS
    mUnavailableReason = QStringLiteral("几何模块未启用 GEOS，SQLite 用例跳过");
    return;
#endif

    // 探针：只判断扩展能否加载；SQL 建库失败属于真实缺陷，不能静默跳过。
    const QString probePath = mDir.filePath(QStringLiteral("probe.sqlite"));
    sqlite3 *db = nullptr;
    if (sqlite3_open_v2(probePath.toUtf8().constData(), &db,
                        SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE, nullptr)
        != SQLITE_OK) {
        mUnavailableReason = QStringLiteral("无法创建探针数据库");
        if (db)
            sqlite3_close_v2(db);
        return;
    }

    QString error;
    mAvailable = loadSpatialite(db, &error);
    if (!mAvailable)
        mUnavailableReason = error;
    sqlite3_close_v2(db);
    QFile::remove(probePath);
}

void TestSqliteProvider::cleanupTestCase()
{
}

bool TestSqliteProvider::requireAvailable()
{
    if (mAvailable)
        return true;
    QTest::qSkip(qPrintable(mUnavailableReason), __FILE__, __LINE__);
    return false;
}

QString TestSqliteProvider::createFixture(const QString &name)
{
    mFixtureError.clear();
    const QString path = mDir.filePath(name + QStringLiteral(".sqlite"));
    QFile::remove(path);

    sqlite3 *db = nullptr;
    if (sqlite3_open_v2(path.toUtf8().constData(), &db,
                        SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE, nullptr)
        != SQLITE_OK) {
        mFixtureError = QStringLiteral("无法创建数据库文件");
        if (db)
            sqlite3_close_v2(db);
        return QString();
    }

    QString error;
    const QStringList statements{
        QStringLiteral("PRAGMA trusted_schema=ON"),
        QStringLiteral("SELECT InitSpatialMetadata(1)"),
        QStringLiteral("CREATE TABLE roads ("
                       "fid INTEGER PRIMARY KEY, name TEXT, lanes INTEGER, built DATETIME)"),
        QStringLiteral("SELECT AddGeometryColumn('roads','geom',4326,'LINESTRING','XY')"),
        QStringLiteral("INSERT INTO roads (fid, name, lanes, built, geom) VALUES "
                       "(1, 'Main', 2, '2024-01-02T03:04:05', "
                       " GeomFromText('LINESTRING(0 0, 1 1)', 4326))"),
        QStringLiteral("INSERT INTO roads (fid, name, lanes, built, geom) VALUES "
                       "(2, 'Side', 1, NULL, "
                       " GeomFromText('LINESTRING(10 10, 11 11)', 4326))"),
        QStringLiteral("INSERT INTO roads (fid, name, lanes, built, geom) VALUES "
                       "(3, 'NoGeom', 0, NULL, NULL)"),
        QStringLiteral("CREATE TABLE plain (id INTEGER PRIMARY KEY, value TEXT)"),
        QStringLiteral("CREATE TABLE custom (gid INTEGER PRIMARY KEY, label TEXT)"),
        QStringLiteral("SELECT AddGeometryColumn('custom','shape',4326,'POINT','XY')"),
    };

    bool ok = loadSpatialite(db, &mFixtureError);
    for (int i = 0; ok && i < statements.size(); ++i) {
        if (!execSqlite(db, statements.at(i), &error)) {
            mFixtureError = error;
            ok = false;
        }
    }
    sqlite3_close_v2(db);

    if (!ok) {
        QFile::remove(path);
        return QString();
    }
    return path;
}

// ---- 用例 ----

void TestSqliteProvider::openAndMetadata()
{
    if (!requireAvailable())
        return;
    const QString path = createFixture(QStringLiteral("metadata"));
    QVERIFY2(!path.isEmpty(), qPrintable(mFixtureError));

    QString error;
    auto provider = SqliteDataProvider::fromUri(makeUri(path, QStringLiteral("roads")),
                                                &error);
    QVERIFY2(provider, qPrintable(error));
    QVERIFY(provider->isValid());
    QCOMPARE(provider->name(), QStringLiteral("sqlite"));
    QCOMPARE(provider->fields().count(), 3);
    QCOMPARE(provider->fields().at(0).name(), QStringLiteral("name"));
    QCOMPARE(provider->fields().at(0).type(), FieldType::String);
    QCOMPARE(provider->fields().at(1).name(), QStringLiteral("lanes"));
    QCOMPARE(provider->fields().at(1).type(), FieldType::Int64);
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

void TestSqliteProvider::iterate()
{
    if (!requireAvailable())
        return;
    const QString path = createFixture(QStringLiteral("iterate"));
    QVERIFY2(!path.isEmpty(), qPrintable(mFixtureError));

    QString error;
    auto provider = SqliteDataProvider::fromUri(makeUri(path, QStringLiteral("roads")),
                                                &error);
    QVERIFY2(provider, qPrintable(error));

    FeatureIterator it = provider->getFeatures();
    Feature f;
    QVERIFY(it.nextFeature(f));
    QCOMPARE(f.id(), FeatureId(1));
    QCOMPARE(f.attribute(0).toString(), QStringLiteral("Main"));
    QCOMPARE(f.attribute(1).toLongLong(), 2LL);
    QVERIFY(f.attribute(2).toDateTime().isValid());
    QCOMPARE(f.attribute(2).toDateTime().date(), QDate(2024, 1, 2));
    QCOMPARE(f.attribute(2).toDateTime().time(), QTime(3, 4, 5));
    QVERIFY(!f.geometry().isNull());

    QVERIFY(it.nextFeature(f));
    QCOMPARE(f.id(), FeatureId(2));
    QVERIFY(!f.attribute(2).isValid());   // SQL NULL

    QVERIFY(it.nextFeature(f));
    QCOMPARE(f.id(), FeatureId(3));
    QVERIFY(f.geometry().isNull());

    QVERIFY(!it.nextFeature(f));
    QVERIFY(it.lastError().isEmpty());   // 正常结束
}

void TestSqliteProvider::filters()
{
    if (!requireAvailable())
        return;
    const QString path = createFixture(QStringLiteral("filters"));
    QVERIFY2(!path.isEmpty(), qPrintable(mFixtureError));

    QString error;
    auto provider = SqliteDataProvider::fromUri(makeUri(path, QStringLiteral("roads")),
                                                &error);
    QVERIFY2(provider, qPrintable(error));

    FeatureRequest request;
    request.setFilterFids({FeatureId(2)});
    FeatureIterator byFid = provider->getFeatures(request);
    Feature f;
    QVERIFY(byFid.nextFeature(f));
    QCOMPARE(f.id(), FeatureId(2));
    QVERIFY(!byFid.nextFeature(f));

    request = FeatureRequest();
    request.setFilterRect(QRectF(9, 9, 3, 3));
    FeatureIterator byRect = provider->getFeatures(request);
    QVERIFY(byRect.nextFeature(f));
    QCOMPARE(f.id(), FeatureId(2));
    QVERIFY(!byRect.nextFeature(f));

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
    request.setNoGeometry(true);
    FeatureIterator noGeom = provider->getFeatures(request);
    QVERIFY(noGeom.nextFeature(f));
    QVERIFY(!f.hasGeometry());
    QCOMPARE(f.attribute(0).toString(), QStringLiteral("Main"));

    request = FeatureRequest();
    request.setSubsetOfAttributes({1});
    FeatureIterator subset = provider->getFeatures(request);
    QVERIFY(subset.nextFeature(f));
    QVERIFY(!f.attribute(0).isValid());
    QCOMPARE(f.attribute(1).toLongLong(), 2LL);
    QVERIFY(!f.attribute(2).isValid());
}

void TestSqliteProvider::crudAndPersistence()
{
    if (!requireAvailable())
        return;
    const QString path = createFixture(QStringLiteral("crud"));
    QVERIFY2(!path.isEmpty(), qPrintable(mFixtureError));

    QString error;
    {
        auto provider = SqliteDataProvider::fromUri(
            makeUri(path, QStringLiteral("roads")), &error);
        QVERIFY2(provider, qPrintable(error));

        Feature added;
        added.setAttributes({QStringLiteral("New"), 3,
                             QDateTime(QDate(2024, 5, 6), QTime(7, 8, 9))});
        added.setGeometry(line(2, 2, 3, 3));
        Feature nullGeom;
        nullGeom.setAttributes({QStringLiteral("NullGeom"), 4, QVariant()});

        QVector<Feature> batch{added, nullGeom};
        QVERIFY2(provider->addFeatures(batch), qPrintable(provider->lastError()));
        QCOMPARE(batch.at(0).id(), FeatureId(4));   // MAX(fid)+1
        QCOMPARE(batch.at(1).id(), FeatureId(5));
        QCOMPARE(provider->featureCount(), qint64(5));

        // 属性更新
        QHash<FeatureId, QHash<int, QVariant>> changes;
        changes.insert(FeatureId(4), {{0, QStringLiteral("Updated")}});
        QVERIFY2(provider->changeAttributeValues(changes),
                 qPrintable(provider->lastError()));

        // 几何更新
        QHash<FeatureId, Geometry> geometries;
        geometries.insert(FeatureId(4), line(5, 5, 6, 6));
        QVERIFY2(provider->changeGeometryValues(geometries),
                 qPrintable(provider->lastError()));

        // 删除无几何要素
        QVERIFY2(provider->deleteFeatures({FeatureId(5)}),
                 qPrintable(provider->lastError()));
        QCOMPARE(provider->featureCount(), qint64(4));

        FeatureRequest request;
        request.setFilterFids({FeatureId(4)});
        FeatureIterator it = provider->getFeatures(request);
        Feature f;
        QVERIFY(it.nextFeature(f));
        QCOMPARE(f.attribute(0).toString(), QStringLiteral("Updated"));
        QCOMPARE(f.attribute(1).toLongLong(), 3LL);
        QVERIFY(f.attribute(2).toDateTime().isValid());
        QCOMPARE(f.attribute(2).toDateTime(), QDateTime(QDate(2024, 5, 6), QTime(7, 8, 9)));
        QVERIFY(f.geometry().equals(line(5, 5, 6, 6)));
    }

    // 关闭后重新打开：改动已持久化
    auto reopened = SqliteDataProvider::fromUri(
        makeUri(path, QStringLiteral("roads")), &error);
    QVERIFY2(reopened, qPrintable(error));
    QCOMPARE(reopened->featureCount(), qint64(4));

    FeatureRequest request;
    request.setFilterFids({FeatureId(4)});
    FeatureIterator it = reopened->getFeatures(request);
    Feature f;
    QVERIFY(it.nextFeature(f));
    QCOMPARE(f.attribute(0).toString(), QStringLiteral("Updated"));
}

void TestSqliteProvider::batchIsAtomic()
{
    if (!requireAvailable())
        return;
    const QString path = createFixture(QStringLiteral("atomic"));
    QVERIFY2(!path.isEmpty(), qPrintable(mFixtureError));

    QString error;
    auto provider = SqliteDataProvider::fromUri(
        makeUri(path, QStringLiteral("roads")), &error);
    QVERIFY2(provider, qPrintable(error));

    // 未知 fid：整批不做
    QHash<FeatureId, QHash<int, QVariant>> changes;
    changes.insert(FeatureId(1), {{0, QStringLiteral("Changed")}});
    changes.insert(FeatureId(999), {{0, QStringLiteral("Ghost")}});
    QVERIFY(!provider->changeAttributeValues(changes));
    QVERIFY(!provider->lastError().isEmpty());

    FeatureRequest request;
    request.setFilterFids({FeatureId(1)});
    FeatureIterator it = provider->getFeatures(request);
    Feature f;
    QVERIFY(it.nextFeature(f));
    QCOMPARE(f.attribute(0).toString(), QStringLiteral("Main"));

    // 未知 fid：整批不删
    QVERIFY(!provider->deleteFeatures({FeatureId(1), FeatureId(999)}));
    QCOMPARE(provider->featureCount(), qint64(3));

    // 属性类型错误：整批不写
    changes.clear();
    QHash<int, QVariant> bad;
    bad.insert(1, QStringLiteral("not-a-number"));
    changes.insert(FeatureId(1), bad);
    QVERIFY(!provider->changeAttributeValues(changes));
    QCOMPARE(provider->featureCount(), qint64(3));
}

void TestSqliteProvider::transactions()
{
    if (!requireAvailable())
        return;
    const QString path = createFixture(QStringLiteral("transactions"));
    QVERIFY2(!path.isEmpty(), qPrintable(mFixtureError));

    QString error;
    auto provider = SqliteDataProvider::fromUri(
        makeUri(path, QStringLiteral("roads")), &error);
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
    QCOMPARE(provider->featureCount(), qint64(3));

    QVERIFY(provider->beginTransaction());
    QVector<Feature> commitBatch{extra};
    QVERIFY(provider->addFeatures(commitBatch));
    QVERIFY(provider->commitTransaction());
    QCOMPARE(provider->featureCount(), qint64(4));

    QVERIFY(!provider->commitTransaction());
    QVERIFY(!provider->rollbackTransaction());
}

void TestSqliteProvider::emptyGeometry()
{
    if (!requireAvailable())
        return;
    const QString path = createFixture(QStringLiteral("emptygeom"));
    QVERIFY2(!path.isEmpty(), qPrintable(mFixtureError));

    QString error;
    auto provider = SqliteDataProvider::fromUri(
        makeUri(path, QStringLiteral("roads")), &error);
    QVERIFY2(provider, qPrintable(error));

    const QRectF before = provider->extent();

    Feature f;
    f.setAttributes({QStringLiteral("Empty"), 1, QVariant()});
    f.setGeometry(Geometry());   // null 几何写 NULL
    QVector<Feature> batch{f};
    QVERIFY(provider->addFeatures(batch));
    QCOMPARE(batch.at(0).id(), FeatureId(4));

    FeatureRequest request;
    request.setFilterFids({FeatureId(4)});
    FeatureIterator it = provider->getFeatures(request);
    Feature out;
    QVERIFY(it.nextFeature(out));
    QVERIFY(out.geometry().isNull());

    const QRectF after = provider->extent();
    QCOMPARE(after, before);   // 空几何不改变范围
}

void TestSqliteProvider::customKeyAndGeometryColumn()
{
    if (!requireAvailable())
        return;
    const QString path = createFixture(QStringLiteral("customkey"));
    QVERIFY2(!path.isEmpty(), qPrintable(mFixtureError));

    QString error;
    auto provider = SqliteDataProvider::fromUri(
        makeUri(path, QStringLiteral("custom"),
                {{QStringLiteral("key"), QStringLiteral("gid")},
                 {QStringLiteral("geometry"), QStringLiteral("shape")}}),
        &error);
    QVERIFY2(provider, qPrintable(error));
    QCOMPARE(provider->fields().count(), 1);
    QCOMPARE(provider->fields().at(0).name(), QStringLiteral("label"));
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

void TestSqliteProvider::registry()
{
    if (!requireAvailable())
        return;
#ifdef OSM_WB_HAVE_SQLITE
    QVERIFY(DataProviderRegistry::instance().contains(QStringLiteral("sqlite")));
#else
    QSKIP("本次构建未启用 SQLite");
#endif
}

void TestSqliteProvider::errorPaths()
{
    if (!requireAvailable())
        return;
    const QString path = createFixture(QStringLiteral("errors"));
    QVERIFY2(!path.isEmpty(), qPrintable(mFixtureError));

    QString error;

    // 缺 layer
    QVERIFY(!SqliteDataProvider::fromUri(makeUri(path, QString()), &error));
    QVERIFY(error.contains(QStringLiteral("layer")));

    // 表不存在
    error.clear();
    QVERIFY(!SqliteDataProvider::fromUri(
        makeUri(path, QStringLiteral("no_such_table")), &error));
    QVERIFY(!error.isEmpty());

    // 非空间表
    error.clear();
    QVERIFY(!SqliteDataProvider::fromUri(
        makeUri(path, QStringLiteral("plain")), &error));
    QVERIFY(!error.isEmpty());

    // 主键列不存在
    error.clear();
    QVERIFY(!SqliteDataProvider::fromUri(
        makeUri(path, QStringLiteral("roads"),
                {{QStringLiteral("key"), QStringLiteral("nokey")}}),
        &error));
    QVERIFY(!error.isEmpty());

    // 指定几何列不存在
    error.clear();
    QVERIFY(!SqliteDataProvider::fromUri(
        makeUri(path, QStringLiteral("roads"),
                {{QStringLiteral("geometry"), QStringLiteral("nogeom")}}),
        &error));
    QVERIFY(!error.isEmpty());

    // 文件不存在
    error.clear();
    QVERIFY(!SqliteDataProvider::fromUri(
        makeUri(mDir.filePath(QStringLiteral("missing.sqlite")),
                QStringLiteral("roads")),
        &error));
    QVERIFY(!error.isEmpty());
}

QTEST_MAIN(TestSqliteProvider)
#include "tst_sqliteprovider.moc"
