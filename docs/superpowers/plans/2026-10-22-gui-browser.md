# GUI Browser 面板 Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** 在 OSM Workbench 中实现 QGIS 风格 Browser 停靠面板：浏览磁盘目录、PostgreSQL/PostGIS 与 SQLite/SpatiaLite 空间库，新建/编辑/移除连接并显示空间表元数据。

**Architecture:** 在 `core` 的 Provider 层增加只读目录发现接口 `DataProviderCatalog`，由各 Provider 实现方言 SQL，GUI 不写数据库查询。`app` 侧用 `BrowserSettings`（INI，不存密码）、`BrowserWorker`（QThread 异步查询）、`PostgresConnectionDialog` 与 `BrowserDock` 组装界面；`MainWindow` 把 Browser 放在 Layers 上方。

**Tech Stack:** C++17、Qt 6 Widgets、QtTest、CMake/Ninja、SQLite3 + mod_spatialite、PostgreSQL QPSQL + PostGIS。

## Global Constraints

- 所有新增代码使用 C++17；命名空间 `core::` / `app::`；成员变量 `m` 前缀。
- 仓库中不得出现机器相关的绝对路径；构建依赖继续使用 `OSM_QT_ROOT`、`OSM_GEOS_ROOT`、`OSM_SPATIALITE_ROOT`、`OSM_PG_ROOT` 等环境变量。
- 密码遵守以下规则：不写入 QSettings、不写日志、不出现在错误文本中；需要记录 URI 时只能用 `DataSourceURI::toMaskedString()`。
- 移除连接配置不得删除数据库；SQLite 目录查询只执行 SELECT/PRAGMA，不修改数据（优先只读打开；只读打开失败或 SpatiaLite 扩展加载失败时回退读写打开）。数据库的编辑/检测/校正由 Provider 写 API 承担。
- 不实现 XML 连接导入/导出；不实现密码持久化；不改动用户已有的 PostgreSQL 对象；PostgreSQL 测试使用临时 schema 并在测试结束删除。
- 现有 22 个测试目标必须保持通过；新增测试目标在 `tests/CMakeLists.txt` 的 Windows PATH 注入块之前注册。
- `.bat` 文件保持 GBK + CRLF，任何任务都不得改写 `scripts/*.bat`。
- UI 文案使用中文；图标用 `makeIcon()` 代码绘制，不新增图片资源。
- 构建命令：`scripts\build.bat debug`。测试命令：`scripts\test.bat` 或
  `ctest --preset ninja-debug -R <test> --output-on-failure`（在仓库根目录执行）。
- PostgreSQL 集成测试只有设置 `OSM_TEST_PG_URI` 且 QPSQL 可用时才执行，否则 `QSKIP`。
- SQLite 集成测试在找不到 `mod_spatialite` 时 `QSKIP`。

---

## File Map

**Core**
- Create `src/core/io/provider/DataProviderCatalog.h` — 目录发现接口与 `DataProviderLayerInfo` 值类型。
- Modify `src/core/io/provider/DataProviderRegistry.h/.cpp` — Catalog 工厂注册与创建。
- Modify `src/core/io/provider/PostgresDataProvider.h/.cpp` — 共享连接助手与 `PostgresCatalog`。
- Modify `src/core/io/provider/SqliteDataProvider.h/.cpp` — 共享打开/扩展助手与 `SqliteCatalog`。

**App**
- Create `src/app/browser/browsersettings.h/.cpp` — 连接配置与最近 SQLite 路径。
- Create `src/app/browser/browserworker.h/.cpp` — 异步目录/元数据查询。
- Create `src/app/ui/dialogs/postgresconnectiondialog.h/.cpp` — 新建/编辑连接对话框。
- Create `src/app/ui/docks/browserdock.h/.cpp` — Browser 面板。
- Modify `src/app/ui/icons.cpp` — 10 个 Browser 图标。
- Modify `src/app/ui/mainwindow.h/.cpp` — 停靠、菜单、默认布局、事件日志。
- Modify `src/app/CMakeLists.txt` — 新源文件。

**Tests / Docs**
- Modify `tests/tst_providerregistry.cpp` — Catalog 注册/创建测试。
- Create `tests/support/spatialitefixture.h` — SpatiaLite 测试夹具。
- Create `tests/tst_sqlitecatalog.cpp`、`tests/tst_postgrescatalog.cpp`、`tests/tst_browsersettings.cpp`、`tests/tst_browserworker.cpp`、`tests/tst_browser.cpp`。
- Modify `tests/CMakeLists.txt` — 新测试目标。
- Modify `docs/design/core-library-design.md` — Catalog/Browser 状态。

---

## Task 1: Catalog 接口与注册表

**Files:**
- Create: `src/core/io/provider/DataProviderCatalog.h`
- Modify: `src/core/io/provider/DataProviderRegistry.h`
- Modify: `src/core/io/provider/DataProviderRegistry.cpp`
- Test: `tests/tst_providerregistry.cpp`

**Interfaces:**
- Consumes: `core::DataSourceURI`、`core::DataProviderRegistry` 既有 `Factory` 模式。
- Produces:
  - `core::DataProviderLayerInfo`
  - `core::DataProviderCatalog::listLayers(QVector<DataProviderLayerInfo> *, QString *)`
  - `DataProviderRegistry::CatalogFactory`
  - `registerCatalogProvider(const QString &, CatalogFactory)`
  - `catalogProviderKeys() const`
  - `createCatalog(const DataSourceURI &, QString * = nullptr) const`
  - `createCatalog(const QString &, QString * = nullptr) const`

> 本任务只实现通用注册表；PostgreSQL/SQLite 内置 Catalog 分别在 Task 2、Task 3 注册。这样每一步都能单独编译、测试、提交。

- [ ] **Step 1: 写失败测试**

在 `tests/tst_providerregistry.cpp` 顶部 include 区加入：

```cpp
#include "io/provider/DataProviderCatalog.h"

#include <utility>
```

在测试类之前加入假 Catalog：

```cpp
namespace {

class FakeCatalog final : public core::DataProviderCatalog
{
public:
    explicit FakeCatalog(QString marker)
        : mMarker(std::move(marker))
    {
    }

    bool listLayers(QVector<core::DataProviderLayerInfo> *layers, QString *error) override
    {
        if (!layers || !error)
            return false;
        layers->clear();
        error->clear();
        core::DataProviderLayerInfo info;
        info.name = mMarker;
        layers->append(info);
        return true;
    }

private:
    QString mMarker;
};

} // namespace
```

在 `TestProviderRegistry` 的 `private slots:` 中加入声明：

```cpp
    void catalogRegisterAndCreate();
    void catalogUnknownScheme();
    void catalogRejectInvalidRegistration();
```

在类外加入实现：

```cpp
void TestProviderRegistry::catalogRegisterAndCreate()
{
    DataProviderRegistry registry;
    QVERIFY(registry.registerCatalogProvider(
        QStringLiteral("fakecat"),
        [](const DataSourceURI &, QString *) -> std::unique_ptr<DataProviderCatalog> {
            return std::unique_ptr<DataProviderCatalog>(new FakeCatalog(QStringLiteral("fake-layer")));
        }));

    QCOMPARE(registry.catalogProviderKeys(), QStringList{ QStringLiteral("fakecat") });

    QString error = QStringLiteral("stale");
    const std::unique_ptr<DataProviderCatalog> catalog =
        registry.createCatalog(DataSourceURI(QStringLiteral("fakecat://demo")), &error);
    QVERIFY2(catalog, qPrintable(error));
    QVERIFY(error.isEmpty());

    QVector<DataProviderLayerInfo> layers;
    QVERIFY(catalog->listLayers(&layers, &error));
    QCOMPARE(layers.size(), 1);
    QCOMPARE(layers.first().name, QStringLiteral("fake-layer"));
}

void TestProviderRegistry::catalogUnknownScheme()
{
    DataProviderRegistry registry;
    QVERIFY(registry.registerCatalogProvider(
        QStringLiteral("known"),
        [](const DataSourceURI &, QString *) -> std::unique_ptr<DataProviderCatalog> {
            return std::unique_ptr<DataProviderCatalog>(new FakeCatalog(QStringLiteral("known")));
        }));

    QString error;
    QVERIFY(!registry.createCatalog(DataSourceURI(QStringLiteral("unknown://demo")), &error));
    QCOMPARE(error, QStringLiteral("未知的数据源类型: unknown"));
}

void TestProviderRegistry::catalogRejectInvalidRegistration()
{
    DataProviderRegistry registry;
    QVERIFY(!registry.registerCatalogProvider(QString(), DataProviderRegistry::CatalogFactory()));
    QVERIFY(!registry.registerCatalogProvider(
        QStringLiteral("nil"), DataProviderRegistry::CatalogFactory()));
    QVERIFY(registry.catalogProviderKeys().isEmpty());

    QVERIFY(registry.registerCatalogProvider(
        QStringLiteral("nil"),
        [](const DataSourceURI &, QString *) -> std::unique_ptr<DataProviderCatalog> {
            return nullptr;
        }));

    QString error;
    QVERIFY(!registry.createCatalog(
        DataSourceURI(QStringLiteral("nil://user:secret@localhost:5432/db")), &error));
    QVERIFY(error.startsWith(QStringLiteral("无法创建数据源目录: ")));
    QVERIFY(!error.contains(QStringLiteral("secret")));
}
```

- [ ] **Step 2: 运行测试，确认编译失败**

Run: `scripts\build.bat debug`

Expected: FAIL，`DataProviderCatalog.h` 不存在，`registerCatalogProvider`/`createCatalog` 未声明。

- [ ] **Step 3: 实现接口与注册表**

创建 `src/core/io/provider/DataProviderCatalog.h`：

```cpp
// ============================================================================
// core/io/provider/DataProviderCatalog.h —— 只读目录发现接口
//
// 职责：按数据源 URI 枚举可打开的空间层（一个“表 + 几何列”一项），供 Browser
//       等界面展示；不读取要素、不统计要素数、不执行任何写操作。
// 设计：Catalog 与 DataProvider 分离，GUI 不写数据库方言 SQL；工厂创建时只
//       校验/保存参数，真正连接与查询在 listLayers() 中完成。
// ============================================================================

#pragma once

#include "data/geometry/CoordinateReferenceSystem.h"
#include "data/geometry/WkbType.h"

#include <QtCore/qmetatype.h>
#include <QtCore/qstring.h>
#include <QtCore/qvector.h>

namespace core {

struct DataProviderLayerInfo
{
    QString schema;            ///< PostgreSQL schema；SQLite 为空
    QString name;              ///< 表名
    QString geometryColumn;    ///< 几何列名
    QString keyColumn;         ///< 整数主键/单列整数唯一索引；空表示不可打开
    WkbType wkbType = WkbType::Unknown;
    CoordinateReferenceSystem crs;
    QString issue;             ///< 非空表示该层无法由 Provider 打开的原因
};

class DataProviderCatalog
{
public:
    virtual ~DataProviderCatalog() = default;

    /**
     * 枚举所有可浏览空间层。
     * @param layers 输出列表；成功时替换内容，失败时清空。
     * @param error 失败原因；成功时清空。
     * @return 是否成功读取目录（单个图层 issue 不影响返回值）。
     */
    virtual bool listLayers(QVector<DataProviderLayerInfo> *layers, QString *error) = 0;
};

} // namespace core

Q_DECLARE_METATYPE(core::DataProviderLayerInfo)
Q_DECLARE_METATYPE(QVector<core::DataProviderLayerInfo>)
```

修改 `src/core/io/provider/DataProviderRegistry.h`：

1. 在 `namespace core {` 后前置声明 `class DataProviderCatalog;`。
2. 在 `using Factory` 后加入：

```cpp
    using CatalogFactory =
        std::function<std::unique_ptr<DataProviderCatalog>(const DataSourceURI &, QString *error)>;
```

3. 在 `providerKeys()` 后加入：

```cpp
    bool registerCatalogProvider(const QString &key, CatalogFactory factory);
    QStringList catalogProviderKeys() const;
    std::unique_ptr<DataProviderCatalog> createCatalog(const DataSourceURI &uri,
                                                       QString *error = nullptr) const;
    std::unique_ptr<DataProviderCatalog> createCatalog(const QString &uri,
                                                       QString *error = nullptr) const;
```

4. 在私有成员 `mFactories` 后加入：

```cpp
    QHash<QString, CatalogFactory> mCatalogFactories;
```

修改 `src/core/io/provider/DataProviderRegistry.cpp`：

1. include 区加入 `#include "io/provider/DataProviderCatalog.h"`。
2. 在 `registerProvider()` 后加入：

```cpp
bool DataProviderRegistry::registerCatalogProvider(const QString &key, CatalogFactory factory)
{
    const QString normalizedKey = key.trimmed().toLower();
    if (normalizedKey.isEmpty() || !factory)
        return false;
    mCatalogFactories.insert(normalizedKey, std::move(factory));
    return true;
}

QStringList DataProviderRegistry::catalogProviderKeys() const
{
    QStringList keys = mCatalogFactories.keys();
    keys.sort();
    return keys;
}

std::unique_ptr<DataProviderCatalog> DataProviderRegistry::createCatalog(
    const DataSourceURI &uri, QString *error) const
{
    if (error)
        error->clear();
    if (!uri.isValid()) {
        if (error)
            *error = QStringLiteral("URI 无效或缺少 scheme");
        return nullptr;
    }

    const QString key = uri.providerKey().trimmed().toLower();
    const auto it = mCatalogFactories.constFind(key);
    if (it == mCatalogFactories.constEnd()) {
        if (error)
            *error = QStringLiteral("未知的数据源类型: %1").arg(key);
        return nullptr;
    }

    std::unique_ptr<DataProviderCatalog> catalog = it.value()(uri, error);
    if (!catalog && error && error->isEmpty())
        *error = QStringLiteral("无法创建数据源目录: %1").arg(uri.toMaskedString());
    return catalog;
}

std::unique_ptr<DataProviderCatalog> DataProviderRegistry::createCatalog(
    const QString &uri, QString *error) const
{
    return createCatalog(DataSourceURI(uri), error);
}
```

- [ ] **Step 4: 运行测试，确认通过**

Run: `scripts\build.bat debug`

Run: `ctest --preset ninja-debug -R tst_providerregistry --output-on-failure`

Expected: PASS，且原有 provider 用例仍全部通过。

- [ ] **Step 5: 提交**

```bash
git add src/core/io/provider/DataProviderCatalog.h src/core/io/provider/DataProviderRegistry.h src/core/io/provider/DataProviderRegistry.cpp tests/tst_providerregistry.cpp
git commit -m "feat(core): 增加 DataProviderCatalog 目录发现接口"
```

---

## Task 2: PostgreSQL Catalog

**Files:**
- Modify: `src/core/io/provider/PostgresDataProvider.h`
- Modify: `src/core/io/provider/PostgresDataProvider.cpp`
- Modify: `src/core/io/provider/DataProviderRegistry.cpp`
- Modify: `tests/tst_providerregistry.cpp`
- Create: `tests/tst_postgrescatalog.cpp`
- Modify: `tests/CMakeLists.txt`

**Interfaces:**
- Consumes: Task 1 的 `DataProviderCatalog`、`DataProviderLayerInfo`、`registerCatalogProvider`；既有 PostgreSQL Provider 的 `s_connectionCounter`、`wkbTypeFromName`、`queryError`。
- Produces:
  - `static std::unique_ptr<DataProviderCatalog> PostgresDataProvider::createCatalog(const DataSourceURI &, QString *)`
  - 内置 Catalog key：`postgresql`、`postgres`
  - 文件内共享助手 `openPostgresDatabase(baseUri, connectionName, QSqlDatabase *out, QString *error)`
  - 失败语义：工厂只校验数据库名，不连接；`listLayers()` 才连接。

- [ ] **Step 1: 写失败测试**

创建 `tests/tst_postgrescatalog.cpp`：

```cpp
#include "io/provider/DataSourceURI.h"
#include "io/provider/PostgresDataProvider.h"

#include <QCoreApplication>
#include <QHash>
#include <QSqlDatabase>
#include <QSqlError>
#include <QSqlQuery>
#include <QUrl>
#include <QtTest>

#include <utility>

using namespace core;

namespace {

QString quoteIdentifier(const QString &identifier)
{
    QString escaped = identifier;
    escaped.replace(QLatin1Char('"'), QStringLiteral("\"\""));
    return QLatin1Char('"') + escaped + QLatin1Char('"');
}

} // namespace

class TestPostgresCatalog : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase();
    void cleanupTestCase();
    void cleanup();

    void factoryValidatesWithoutConnecting();
    void listsSpatialLayers();

private:
    bool execOn(QSqlDatabase &db, const QString &sql, QString *error);
    QString createFixture(const QString &suffix, QString *error);
    bool requireAvailable();

    QString mBaseUri;
    QString mAdminConnection;
    bool mAvailable = false;
    int mCounter = 0;
    QStringList mSchemas;
};

bool TestPostgresCatalog::execOn(QSqlDatabase &db, const QString &sql, QString *error)
{
    QSqlQuery query(db);
    if (query.exec(sql))
        return true;
    if (error) {
        *error = QStringLiteral("%1: %2").arg(sql, query.lastError().text());
    }
    return false;
}

void TestPostgresCatalog::initTestCase()
{
    mBaseUri = qEnvironmentVariable("OSM_TEST_PG_URI");
    if (mBaseUri.isEmpty()) {
        qInfo() << "OSM_TEST_PG_URI 未设置，跳过 PostgreSQL 目录集成测试";
        return;
    }
    if (!QSqlDatabase::isDriverAvailable(QStringLiteral("QPSQL"))) {
        qWarning() << "QPSQL 驱动不可用，跳过 PostgreSQL 目录集成测试";
        return;
    }

    const QUrl url(mBaseUri);
    mAdminConnection = QStringLiteral("osm_wb_pg_catalog_test_%1")
                           .arg(QCoreApplication::applicationPid());
    bool opened = false;
    QString connectionError;
    {
        QSqlDatabase db = QSqlDatabase::addDatabase(QStringLiteral("QPSQL"), mAdminConnection);
        db.setHost(url.host());
        db.setPort(url.port(5432));
        QString databaseName = url.path();
        if (databaseName.startsWith(QLatin1Char('/')))
            databaseName.remove(0, 1);
        db.setDatabaseName(databaseName);
        QString userName = url.userName(QUrl::FullyDecoded);
        if (userName.isNull())
            userName = url.userName();
        QString password = url.password(QUrl::FullyDecoded);
        if (password.isNull())
            password = url.password();
        db.setUserName(userName);
        db.setPassword(password);
        opened = db.open();
        if (!opened)
            connectionError = db.lastError().text();
    }
    if (!opened) {
        QSqlDatabase::removeDatabase(mAdminConnection);
        mAdminConnection.clear();
        qWarning() << "无法连接 PostgreSQL，跳过集成测试:" << connectionError;
        return;
    }

    {
        QSqlDatabase db = QSqlDatabase::database(mAdminConnection, false);
        QSqlQuery query(db);
        if (!query.exec(QStringLiteral("SELECT postgis_version()"))) {
            qWarning() << "数据库未安装 PostGIS，跳过集成测试:" << query.lastError().text();
        } else {
            mAvailable = true;
        }
    }

    if (!mAvailable) {
        {
            QSqlDatabase db = QSqlDatabase::database(mAdminConnection, false);
            db.close();
        }
        QSqlDatabase::removeDatabase(mAdminConnection);
        mAdminConnection.clear();
    }
}

void TestPostgresCatalog::cleanupTestCase()
{
    if (!mAdminConnection.isEmpty()) {
        {
            QSqlDatabase db = QSqlDatabase::database(mAdminConnection, false);
            for (const QString &schema : std::as_const(mSchemas)) {
                QSqlQuery query(db);
                query.exec(QStringLiteral("DROP SCHEMA IF EXISTS %1 CASCADE")
                               .arg(quoteIdentifier(schema)));
            }
            db.close();
        }
        QSqlDatabase::removeDatabase(mAdminConnection);
    }
}

void TestPostgresCatalog::cleanup()
{
    if (mAvailable && !mAdminConnection.isEmpty()) {
        QSqlDatabase db = QSqlDatabase::database(mAdminConnection, false);
        for (const QString &schema : std::as_const(mSchemas)) {
            QSqlQuery query(db);
            query.exec(QStringLiteral("DROP SCHEMA IF EXISTS %1 CASCADE")
                           .arg(quoteIdentifier(schema)));
        }
    }
    mSchemas.clear();
}

bool TestPostgresCatalog::requireAvailable()
{
    if (mAvailable)
        return true;
    QTest::qSkip("OSM_TEST_PG_URI/QPSQL/PostGIS 不可用，跳过 PostgreSQL 目录集成测试",
                 __FILE__, __LINE__);
    return false;
}

QString TestPostgresCatalog::createFixture(const QString &suffix, QString *error)
{
    if (!requireAvailable())
        return QString();

    const QString schema = QStringLiteral("osm_wb_%1_%2_%3")
                               .arg(QCoreApplication::applicationPid())
                               .arg(++mCounter)
                               .arg(suffix);
    QSqlDatabase db = QSqlDatabase::database(mAdminConnection, false);
    if (!execOn(db, QStringLiteral("CREATE SCHEMA %1").arg(quoteIdentifier(schema)), error))
        return QString();
    mSchemas.append(schema);

    const QString q = quoteIdentifier(schema);
    if (!execOn(db, QStringLiteral(
                    "CREATE TABLE %1.roads ("
                    " id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,"
                    " name text, geom geometry(LineString, 4326))").arg(q), error)
        || !execOn(db, QStringLiteral(
                    "CREATE TABLE %1.custom ("
                    " code integer NOT NULL,"
                    " label text, geom geometry(Point, 3857))").arg(q), error)
        || !execOn(db, QStringLiteral(
                    "CREATE UNIQUE INDEX %1_code_uq ON %1.custom (code)")
                       .arg(q), error)
        || !execOn(db, QStringLiteral(
                    "CREATE TABLE %1.nokey ("
                    " name text PRIMARY KEY, geom geometry(Point, 4326))").arg(q), error)
        || !execOn(db, QStringLiteral(
                    "CREATE TABLE %1.plain ("
                    " id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY, value text)")
                       .arg(q), error)) {
        return QString();
    }
    return schema;
}

void TestPostgresCatalog::factoryValidatesWithoutConnecting()
{
    QString error;
    const auto invalid = PostgresDataProvider::createCatalog(
        DataSourceURI(QStringLiteral("postgresql://alice:secret@localhost:5432/")), &error);
    QVERIFY(!invalid);
    QVERIFY(error.contains(QStringLiteral("数据库")));
    QVERIFY(!error.contains(QStringLiteral("secret")));

    error.clear();
    const auto catalog = PostgresDataProvider::createCatalog(
        DataSourceURI(QStringLiteral("postgresql://alice:secret@localhost:5432/gis")), &error);
    QVERIFY2(catalog, qPrintable(error));
    QVERIFY(error.isEmpty());
}

void TestPostgresCatalog::listsSpatialLayers()
{
    if (!requireAvailable())
        return;

    QString error;
    const QString schema = createFixture(QStringLiteral("catalog"), &error);
    QVERIFY2(!schema.isEmpty(), qPrintable(error));

    const auto catalog = PostgresDataProvider::createCatalog(
        DataSourceURI(mBaseUri), &error);
    QVERIFY2(catalog, qPrintable(error));

    QVector<DataProviderLayerInfo> allLayers;
    QVERIFY2(catalog->listLayers(&allLayers, &error), qPrintable(error));

    QVector<DataProviderLayerInfo> ours;
    for (const DataProviderLayerInfo &layer : std::as_const(allLayers)) {
        QVERIFY(layer.schema != QStringLiteral("pg_catalog"));
        QVERIFY(layer.schema != QStringLiteral("information_schema"));
        QVERIFY(!layer.schema.startsWith(QStringLiteral("pg_")));
        if (layer.schema == schema)
            ours.append(layer);
    }
    QCOMPARE(ours.size(), 3);

    QHash<QString, DataProviderLayerInfo> byTable;
    for (const DataProviderLayerInfo &layer : std::as_const(ours))
        byTable.insert(layer.name, layer);
    QVERIFY(byTable.contains(QStringLiteral("roads")));
    QVERIFY(byTable.contains(QStringLiteral("custom")));
    QVERIFY(byTable.contains(QStringLiteral("nokey")));
    QVERIFY(!byTable.contains(QStringLiteral("plain")));

    const DataProviderLayerInfo roads = byTable.value(QStringLiteral("roads"));
    QCOMPARE(roads.geometryColumn, QStringLiteral("geom"));
    QCOMPARE(roads.keyColumn, QStringLiteral("id"));
    QCOMPARE(roads.wkbType, WkbType::LineString);
    QCOMPARE(roads.crs.authId(), QStringLiteral("EPSG:4326"));
    QVERIFY(roads.issue.isEmpty());

    const DataProviderLayerInfo custom = byTable.value(QStringLiteral("custom"));
    QCOMPARE(custom.geometryColumn, QStringLiteral("geom"));
    QCOMPARE(custom.keyColumn, QStringLiteral("code"));
    QCOMPARE(custom.wkbType, WkbType::Point);
    QCOMPARE(custom.crs.authId(), QStringLiteral("EPSG:3857"));
    QVERIFY(custom.issue.isEmpty());

    const DataProviderLayerInfo nokey = byTable.value(QStringLiteral("nokey"));
    QVERIFY(nokey.keyColumn.isEmpty());
    QVERIFY(!nokey.issue.isEmpty());
    QCOMPARE(nokey.wkbType, WkbType::Point);
    QCOMPARE(nokey.crs.authId(), QStringLiteral("EPSG:4326"));
}

QTEST_GUILESS_MAIN(TestPostgresCatalog)

#include "tst_postgrescatalog.moc"
```

在 `tests/CMakeLists.txt` 的 Windows PATH 块之前加入（有 SQLite 时位于 `tst_sqliteprovider` 块之后，无 SQLite 时直接放在 GEOS 块之后）：

```cmake
qt_add_executable(tst_postgrescatalog tst_postgrescatalog.cpp)
target_link_libraries(tst_postgrescatalog PRIVATE osm_core Qt6::Test)
add_test(NAME tst_postgrescatalog COMMAND tst_postgrescatalog)
```

在 `tests/tst_providerregistry.cpp` 的测试类 `private slots:` 中加入：

```cpp
    void catalogBuiltinsIncludePostgres();
```

实现：

```cpp
void TestProviderRegistry::catalogBuiltinsIncludePostgres()
{
    const DataProviderRegistry &registry = DataProviderRegistry::instance();
    const QStringList keys = registry.catalogProviderKeys();
    QVERIFY(keys.contains(QStringLiteral("postgresql")));
    QVERIFY(keys.contains(QStringLiteral("postgres")));
    QVERIFY(!keys.contains(QStringLiteral("memory")));

    QString error;
    QVERIFY(!registry.createCatalog(
        DataSourceURI(QStringLiteral("postgresql://alice:topsecret@localhost:5432/")), &error));
    QVERIFY(!error.isEmpty());
    QVERIFY(!error.contains(QStringLiteral("topsecret")));
}
```

- [ ] **Step 2: 运行测试，确认失败**

Run: `scripts\build.bat debug`

Expected: FAIL，`PostgresDataProvider::createCatalog` 不存在；`tst_providerregistry` 的内置 Catalog key 断言失败。

- [ ] **Step 3: 实现 PostgreSQL 连接助手与 Catalog**

修改 `src/core/io/provider/PostgresDataProvider.h`：

1. 在 `namespace core {` 后加 `class DataProviderCatalog;`。
2. 在 `static std::unique_ptr<DataProvider> fromUri(...)` 后加：

```cpp
    /// 只读目录发现工厂：仅校验 URI 中的数据库名，不建立连接。
    static std::unique_ptr<DataProviderCatalog> createCatalog(const DataSourceURI &uri,
                                                               QString *error);
```

修改 `src/core/io/provider/PostgresDataProvider.cpp`：

1. include 区加入 `#include "io/provider/DataProviderCatalog.h"`。
2. 在匿名命名空间的 `isIntegerTypeName()` 之后加入连接助手：

```cpp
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
```

3. 将 `PostgresDataProvider::openConnection()` 的连接创建部分替换为：

```cpp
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
```

4. 在匿名命名空间闭合 `}` 之前加入文件内 Catalog：

```cpp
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

        QVector<DataProviderLayerInfo> result;
        {
            QSqlQuery query(db);
            const QString sql = QStringLiteral(
                "SELECT g.f_table_schema, g.f_table_name, g.f_geometry_column, g.srid, g.type "
                "FROM geometry_columns g "
                "JOIN information_schema.tables t "
                "  ON t.table_schema = g.f_table_schema "
                " AND t.table_name = g.f_table_name "
                " AND t.table_type = 'BASE TABLE' "
                "WHERE g.f_table_schema NOT IN ('pg_catalog', 'information_schema') "
                "  AND g.f_table_schema NOT LIKE 'pg\\_%' ESCAPE '\\' "
                "ORDER BY g.f_table_schema, g.f_table_name, g.f_geometry_column");
            if (!query.prepare(sql) || !query.exec()) {
                *error = queryError(
                    QStringLiteral("读取空间表目录失败（数据库是否安装 PostGIS？）"), query);
                return false;
            }
            while (query.next()) {
                DataProviderLayerInfo info;
                info.schema = query.value(0).toString();
                info.name = query.value(1).toString();
                info.geometryColumn = query.value(2).toString();
                const int srid = query.value(3).toInt();
                info.wkbType = wkbTypeFromName(query.value(4).toString());
                if (srid > 0)
                    info.crs = CoordinateReferenceSystem::fromEpsgCode(srid);
                result.append(info);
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
            if (info.keyColumn.isEmpty())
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
```

5. 在 `PostgresDataProvider::fromUri()` 之前加入静态工厂：

```cpp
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
```

- [ ] **Step 4: 注册 PostgreSQL Catalog**

在 `DataProviderRegistry::registerBuiltinProviders()` 的 PostgreSQL Provider 注册后加入：

```cpp
    auto postgresCatalogFactory = [](const DataSourceURI &uri, QString *error)
        -> std::unique_ptr<DataProviderCatalog> {
        return PostgresDataProvider::createCatalog(uri, error);
    };
    registerCatalogProvider(QStringLiteral("postgresql"), postgresCatalogFactory);
    registerCatalogProvider(QStringLiteral("postgres"), postgresCatalogFactory);
```

- [ ] **Step 5: 运行测试，确认通过**

Run: `scripts\build.bat debug`

Run: `ctest --preset ninja-debug -R "tst_providerregistry|tst_postgrescatalog" --output-on-failure`

Expected: PASS。未设置 `OSM_TEST_PG_URI` 时 `tst_postgrescatalog` 的集成用例 QSKIP，`factoryValidatesWithoutConnecting` 仍通过。

- [ ] **Step 6: 提交**

```bash
git add src/core/io/provider/PostgresDataProvider.h src/core/io/provider/PostgresDataProvider.cpp src/core/io/provider/DataProviderRegistry.cpp tests/tst_providerregistry.cpp tests/tst_postgrescatalog.cpp tests/CMakeLists.txt
git commit -m "feat(core): 实现 PostgreSQL 空间目录"
```

---

## Task 3: SQLite Catalog

**Files:**
- Modify: `src/core/io/provider/SqliteDataProvider.h`
- Modify: `src/core/io/provider/SqliteDataProvider.cpp`
- Modify: `src/core/io/provider/DataProviderRegistry.cpp`
- Modify: `tests/tst_providerregistry.cpp`
- Modify: `tests/tst_sqliteprovider.cpp`
- Create: `tests/support/spatialitefixture.h`
- Create: `tests/tst_sqlitecatalog.cpp`
- Modify: `tests/CMakeLists.txt`

**Interfaces:**
- Consumes: Task 1 的 Catalog 接口；既有 SQLite Provider 的 `quoteIdentifier`、`sqliteMessage`、`execSql`、`prepareSql`、`Statement`、`wkbTypeFromSqliteValue`、`columnIsUnique`。
- Produces:
  - `static std::unique_ptr<DataProviderCatalog> SqliteDataProvider::createCatalog(const DataSourceURI &, QString *)`
  - 内置 Catalog key：`sqlite`（`OSM_WB_HAVE_SQLITE` 下）
  - 测试夹具 `tests/support/spatialitefixture.h`
  - 共享助手 `openSqliteDatabase(path, flags, sqlite3 **out, QString *error)`、`loadSpatialiteExtension(sqlite3 *, const DataSourceURI &, QString *)`

- [ ] **Step 1: 写失败测试**

创建 `tests/support/spatialitefixture.h`：

```cpp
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
            *error = sqliteError(QStringLiteral("加载 SpatiaLite 扩展失败"), db);
        return false;
    }

    if (!execSqlite(db, QStringLiteral("PRAGMA trusted_schema=ON"), error))
        return false;

    sqlite3_stmt *stmt = nullptr;
    rc = sqlite3_prepare_v2(db, "SELECT spatialite_version()", -1, &stmt, nullptr);
    if (rc != SQLITE_OK || !stmt) {
        if (error)
            *error = sqliteError(QStringLiteral("调用 spatialite_version() 失败"), db);
        sqlite3_finalize(stmt);
        return false;
    }
    const bool ok = sqlite3_step(stmt) == SQLITE_ROW;
    if (!ok && error)
        *error = sqliteError(QStringLiteral("spatialite_version() 未返回结果"), db);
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
            *error = sqliteError(QStringLiteral("打开内存数据库失败"), db);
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
            *error = sqliteError(QStringLiteral("创建测试数据库失败"), db);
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
```

创建 `tests/tst_sqlitecatalog.cpp`：

```cpp
#include "support/spatialitefixture.h"

#include "io/provider/DataSourceURI.h"
#include "io/provider/SqliteDataProvider.h"

#include <QFile>
#include <QHash>
#include <QTemporaryDir>
#include <QUrl>
#include <QtTest>

#include <algorithm>
#include <utility>

using namespace core;

class TestSqliteCatalog : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase();
    void factoryValidatesPath();
    void listsSpatialLayers();
    void rejectsMissingFile();
    void rejectsPlainDatabase();

private:
    QTemporaryDir mTempDir;
    QString mFixture;
    QString mProbeError;
};

void TestSqliteCatalog::initTestCase()
{
    QVERIFY(mTempDir.isValid());
    if (!test_support::probeSpatialite(&mProbeError))
        QSKIP(qPrintable(mProbeError));

    mFixture = mTempDir.filePath(QStringLiteral("catalog.sqlite"));
    QString error;
    QVERIFY2(test_support::createSpatialiteFixture(mFixture, &error), qPrintable(error));
}

void TestSqliteCatalog::factoryValidatesPath()
{
    QString error;
    const auto missingPath = SqliteDataProvider::createCatalog(DataSourceURI(), &error);
    QVERIFY(!missingPath);
    QVERIFY(error.contains(QStringLiteral("路径")));

    error.clear();
    const auto deferred = SqliteDataProvider::createCatalog(
        DataSourceURI(QStringLiteral("sqlite:///does/not/exist.sqlite")), &error);
    QVERIFY2(deferred, qPrintable(error));
    QVERIFY(error.isEmpty());
}

void TestSqliteCatalog::listsSpatialLayers()
{
    DataSourceURI uri;
    uri.setProviderKey(QStringLiteral("sqlite"));
    uri.setPath(mFixture);

    QString error;
    const auto catalog = SqliteDataProvider::createCatalog(uri, &error);
    QVERIFY2(catalog, qPrintable(error));

    QVector<DataProviderLayerInfo> layers;
    QVERIFY2(catalog->listLayers(&layers, &error), qPrintable(error));
    QCOMPARE(layers.size(), 3);

    QHash<QString, DataProviderLayerInfo> byName;
    for (const DataProviderLayerInfo &layer : std::as_const(layers))
        byName.insert(layer.name, layer);
    QVERIFY(byName.contains(QStringLiteral("roads")));
    QVERIFY(byName.contains(QStringLiteral("parcels")));
    QVERIFY(byName.contains(QStringLiteral("nokey")));
    QVERIFY(!byName.contains(QStringLiteral("plain")));

    const DataProviderLayerInfo roads = byName.value(QStringLiteral("roads"));
    QCOMPARE(roads.geometryColumn, QStringLiteral("geom"));
    QCOMPARE(roads.keyColumn, QStringLiteral("fid"));
    QCOMPARE(roads.wkbType, WkbType::LineString);
    QCOMPARE(roads.crs.authId(), QStringLiteral("EPSG:4326"));
    QVERIFY(roads.issue.isEmpty());

    const DataProviderLayerInfo parcels = byName.value(QStringLiteral("parcels"));
    QCOMPARE(parcels.geometryColumn, QStringLiteral("shape"));
    QCOMPARE(parcels.keyColumn, QStringLiteral("parcel_id"));
    QCOMPARE(parcels.wkbType, WkbType::Polygon);
    QCOMPARE(parcels.crs.authId(), QStringLiteral("EPSG:3857"));
    QVERIFY(parcels.issue.isEmpty());

    const DataProviderLayerInfo nokey = byName.value(QStringLiteral("nokey"));
    QVERIFY(nokey.keyColumn.isEmpty());
    QVERIFY(!nokey.issue.isEmpty());
    QCOMPARE(nokey.wkbType, WkbType::Point);
    QCOMPARE(nokey.crs.authId(), QStringLiteral("EPSG:4326"));
}

void TestSqliteCatalog::rejectsMissingFile()
{
    const QString missing = mTempDir.filePath(QStringLiteral("missing.sqlite"));
    DataSourceURI uri;
    uri.setProviderKey(QStringLiteral("sqlite"));
    uri.setPath(missing);

    QString error;
    const auto catalog = SqliteDataProvider::createCatalog(uri, &error);
    QVERIFY2(catalog, qPrintable(error));
    QVector<DataProviderLayerInfo> layers;
    QVERIFY(!catalog->listLayers(&layers, &error));
    QVERIFY(error.contains(QStringLiteral("不存在")));
}

void TestSqliteCatalog::rejectsPlainDatabase()
{
    const QString path = mTempDir.filePath(QStringLiteral("plain.sqlite"));
    sqlite3 *db = nullptr;
    QCOMPARE(sqlite3_open(QFile::encodeName(path).constData(), &db), SQLITE_OK);
    QString error;
    QVERIFY(test_support::execSqlite(
        db, QStringLiteral("CREATE TABLE t (id INTEGER PRIMARY KEY, value TEXT);"), &error));
    sqlite3_close(db);

    DataSourceURI uri;
    uri.setProviderKey(QStringLiteral("sqlite"));
    uri.setPath(path);
    error.clear();
    const auto catalog = SqliteDataProvider::createCatalog(uri, &error);
    QVERIFY2(catalog, qPrintable(error));

    QVector<DataProviderLayerInfo> layers;
    QVERIFY(!catalog->listLayers(&layers, &error));
    QVERIFY(error.contains(QStringLiteral("geometry_columns")));
}

QTEST_GUILESS_MAIN(TestSqliteCatalog)

#include "tst_sqlitecatalog.moc"
```

在 `tests/CMakeLists.txt` 的 SQLite 条件块中追加：

```cmake
    qt_add_executable(tst_sqlitecatalog tst_sqlitecatalog.cpp)
    target_link_libraries(tst_sqlitecatalog PRIVATE osm_core Qt6::Test SQLite3::SQLite3)
    add_test(NAME tst_sqlitecatalog COMMAND tst_sqlitecatalog)
```

在 `tests/tst_providerregistry.cpp` 的 `catalogBuiltinsIncludePostgres()` 中加入：

```cpp
#ifdef OSM_WB_HAVE_SQLITE
    QVERIFY(keys.contains(QStringLiteral("sqlite")));
#else
    QVERIFY(!keys.contains(QStringLiteral("sqlite")));
#endif
```

- [ ] **Step 2: 运行测试，确认失败**

Run: `scripts\build.bat debug`

Expected: FAIL，`SqliteDataProvider::createCatalog` 不存在；`tst_providerregistry` 的 `sqlite` key 断言失败。

- [ ] **Step 3: 抽取 SQLite 共享助手**

修改 `src/core/io/provider/SqliteDataProvider.h`：

1. 在 `namespace core {` 后加 `class DataProviderCatalog;`。
2. 在 `fromUri` 后加：

```cpp
    /// 只读目录发现工厂：只校验路径，不打开数据库。
    static std::unique_ptr<DataProviderCatalog> createCatalog(const DataSourceURI &uri,
                                                               QString *error);
```

修改 `src/core/io/provider/SqliteDataProvider.cpp`：

1. include 区加入 `#include "io/provider/DataProviderCatalog.h"`。
2. 在 `columnIsUnique()` 之后加入共享助手：

```cpp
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
```

3. 将 `SqliteDataProvider::openDatabase()` 替换为：

```cpp
bool SqliteDataProvider::openDatabase(const DataSourceURI &uri, QString *error)
{
    mPath = uri.path();
    return openSqliteDatabase(mPath, SQLITE_OPEN_READWRITE, &mDb, error);
}
```

4. 将 `SqliteDataProvider::loadSpatialite()` 替换为：

```cpp
bool SqliteDataProvider::loadSpatialite(const DataSourceURI &uri, QString *error)
{
    return loadSpatialiteExtension(mDb, uri, error);
}
```

5. 让既有 `tests/tst_sqliteprovider.cpp` 复用同一套 harness（规格 9.2
   “复用其建库/加载 SpatiaLite 的测试 harness”），避免两套加载逻辑漂移。

在 include 区 `#include "io/provider/SqliteDataProvider.h"` 之后加入：

```cpp
#include "support/spatialitefixture.h"
```

删除匿名命名空间中现有的 `spatialiteLocation()`、`execSqlite()`、
`loadSpatialite()` 三个函数（从 `QString spatialiteLocation()` 到
`loadSpatialite()` 的闭合 `}`），在原位置改为：

```cpp
using test_support::execSqlite;
using test_support::loadSpatialite;
```

`makeUri()`、`line()` 与全部用例保持不变；共享 `loadSpatialite()` 额外执行
`PRAGMA trusted_schema=ON` 与 `spatialite_version()` 自检，不改变既有断言。

- [ ] **Step 4: 实现 SQLite Catalog**

在 `SqliteDataProvider.cpp` 匿名命名空间闭合 `}` 之前加入：

```cpp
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

        {
            Statement stmt;
            if (!prepareSql(mDb,
                            QStringLiteral("SELECT 1 FROM sqlite_master "
                                           "WHERE name = 'geometry_columns' COLLATE NOCASE LIMIT 1"),
                            stmt.out(), error)) {
                return false;
            }
            if (sqlite3_step(stmt.get()) != SQLITE_ROW) {
                *error = QStringLiteral("不是 SpatiaLite 空间数据库（缺少 geometry_columns）");
                return false;
            }
        }

        QVector<DataProviderLayerInfo> result;
        QHash<QString, QString> keyCache;
        QHash<QString, QString> issueCache;
        {
            Statement stmt;
            const QString sql = QStringLiteral(
                "SELECT g.f_table_name, g.f_geometry_column, g.geometry_type, g.srid "
                "FROM geometry_columns g "
                "JOIN sqlite_master m "
                "  ON m.name = g.f_table_name COLLATE NOCASE AND m.type = 'table' "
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

                if (!keyCache.contains(info.name)) {
                    QString key;
                    QString issue;
                    if (!determineSqliteKey(mDb, info.name, &key, &issue, error))
                        return false;
                    keyCache.insert(info.name, key);
                    issueCache.insert(info.name, issue);
                }
                info.keyColumn = keyCache.value(info.name);
                info.issue = issueCache.value(info.name);
                result.append(info);
            }
            if (rc != SQLITE_DONE) {
                *error = sqliteMessage(mDb, QStringLiteral("读取 geometry_columns 失败"));
                return false;
            }
        }

        *layers = std::move(result);
        return true;
    }

private:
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
```

在 `SqliteDataProvider::fromUri()` 之前加入静态工厂：

```cpp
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
```

- [ ] **Step 5: 注册 SQLite Catalog**

在 `DataProviderRegistry::registerBuiltinProviders()` 的 SQLite Provider 条件块内加入：

```cpp
    registerCatalogProvider(QStringLiteral("sqlite"),
                            [](const DataSourceURI &uri, QString *error)
                                -> std::unique_ptr<DataProviderCatalog> {
        return SqliteDataProvider::createCatalog(uri, error);
    });
```

- [ ] **Step 6: 运行测试，确认通过**

Run: `scripts\build.bat debug`

Run: `ctest --preset ninja-debug -R "tst_providerregistry|tst_sqlitecatalog|tst_sqliteprovider" --output-on-failure`

Expected: PASS；找不到 SpatiaLite 时 `tst_sqlitecatalog` QSKIP，`tst_sqliteprovider` 原有行为不变。

- [ ] **Step 7: 提交**

```bash
git add src/core/io/provider/SqliteDataProvider.h src/core/io/provider/SqliteDataProvider.cpp src/core/io/provider/DataProviderRegistry.cpp tests/tst_providerregistry.cpp tests/tst_sqlitecatalog.cpp tests/tst_sqliteprovider.cpp tests/support/spatialitefixture.h tests/CMakeLists.txt
git commit -m "feat(core): 实现 SQLite 空间目录"
```

---

## Task 4: BrowserSettings

**Files:**
- Create: `src/app/browser/browsersettings.h`
- Create: `src/app/browser/browsersettings.cpp`
- Create: `tests/tst_browsersettings.cpp`
- Modify: `tests/CMakeLists.txt`

**Interfaces:**
- Consumes: QtCore `QSettings`、`QFileInfo`、`QDir`。
- Produces:
  - `app::PostgresConnectionProfile`
  - `app::BrowserSettings(const QString &iniFile = QString())`
  - `postgresProfiles() const`
  - `savePostgresProfile(const PostgresConnectionProfile &)`
  - `removePostgresProfile(const QString &id)`
  - `hasPostgresProfileName(const QString &name, const QString &exceptId = QString()) const`
  - `recentSqlitePaths() const`
  - `addRecentSqlitePath(const QString &path)`
  - `removeRecentSqlitePath(const QString &path)`
  - INI key：`browser/postgres/connections`、`browser/sqlite/recent`

- [ ] **Step 1: 写失败测试**

创建 `tests/tst_browsersettings.cpp`：

```cpp
#include "browser/browsersettings.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QSettings>
#include <QTemporaryDir>
#include <QtTest>

using namespace app;

class TestBrowserSettings : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase();
    void init();

    void profileCrudOrderAndDedupe();
    void profileNameLookup();
    void invalidEntriesAreIgnored();
    void recentPathsNormalizeDedupeAndLimit();
    void noPasswordKeysAreWritten();

private:
    QTemporaryDir mTempDir;
    QString mIni;
};

void TestBrowserSettings::initTestCase()
{
    QVERIFY(mTempDir.isValid());
    mIni = mTempDir.filePath(QStringLiteral("browser.ini"));
}

void TestBrowserSettings::init()
{
    QFile::remove(mIni);
}

void TestBrowserSettings::profileCrudOrderAndDedupe()
{
    BrowserSettings settings(mIni);

    PostgresConnectionProfile first;
    first.id = QStringLiteral("id-a");
    first.name = QStringLiteral("Alpha");
    first.host = QStringLiteral("db1.example");
    first.port = 5432;
    first.database = QStringLiteral("one");
    first.userName = QStringLiteral("alice");

    PostgresConnectionProfile second;
    second.id = QStringLiteral("id-b");
    second.name = QStringLiteral("Beta");
    second.host = QStringLiteral("db2.example");
    second.port = 5433;
    second.database = QStringLiteral("two");
    second.userName = QStringLiteral("bob");

    QVERIFY(settings.savePostgresProfile(first));
    QVERIFY(settings.savePostgresProfile(second));
    QVector<PostgresConnectionProfile> profiles = settings.postgresProfiles();
    QCOMPARE(profiles.size(), 2);
    QCOMPARE(profiles.at(0).id, QStringLiteral("id-a"));
    QCOMPARE(profiles.at(1).id, QStringLiteral("id-b"));

    first.name = QStringLiteral("Alpha Renamed");
    first.port = 5433;
    QVERIFY(settings.savePostgresProfile(first));
    profiles = settings.postgresProfiles();
    QCOMPARE(profiles.size(), 2);
    QCOMPARE(profiles.at(0).name, QStringLiteral("Alpha Renamed"));
    QCOMPARE(profiles.at(0).port, 5433);

    QVERIFY(settings.removePostgresProfile(QStringLiteral("id-a")));
    QCOMPARE(settings.postgresProfiles().size(), 1);
    QVERIFY(!settings.removePostgresProfile(QStringLiteral("id-a")));

    BrowserSettings reopened(mIni);
    QCOMPARE(reopened.postgresProfiles().size(), 1);
    QCOMPARE(reopened.postgresProfiles().first().id, QStringLiteral("id-b"));
}

void TestBrowserSettings::profileNameLookup()
{
    BrowserSettings settings(mIni);
    PostgresConnectionProfile profile;
    profile.id = QStringLiteral("id-x");
    profile.name = QStringLiteral("Alpha");
    profile.host = QStringLiteral("localhost");
    profile.port = 5432;
    profile.database = QStringLiteral("gis");
    profile.userName = QStringLiteral("alice");
    QVERIFY(settings.savePostgresProfile(profile));

    QVERIFY(settings.hasPostgresProfileName(QStringLiteral("Alpha")));
    QVERIFY(settings.hasPostgresProfileName(QStringLiteral("alpha")));
    QVERIFY(settings.hasPostgresProfileName(QStringLiteral("ALPHA")));
    QVERIFY(!settings.hasPostgresProfileName(QStringLiteral("alpha"), QStringLiteral("id-x")));
    QVERIFY(!settings.hasPostgresProfileName(QStringLiteral("beta")));
}

void TestBrowserSettings::invalidEntriesAreIgnored()
{
    {
        QSettings raw(mIni, QSettings::IniFormat);
        raw.remove(QStringLiteral("browser/postgres/connections"));
        raw.beginWriteArray(QStringLiteral("browser/postgres/connections"), 4);

        raw.setArrayIndex(0);
        raw.setValue(QStringLiteral("id"), QStringLiteral("valid"));
        raw.setValue(QStringLiteral("name"), QStringLiteral("Valid"));
        raw.setValue(QStringLiteral("host"), QStringLiteral("localhost"));
        raw.setValue(QStringLiteral("port"), 5432);
        raw.setValue(QStringLiteral("database"), QStringLiteral("gis"));
        raw.setValue(QStringLiteral("username"), QStringLiteral("alice"));

        raw.setArrayIndex(1);
        raw.setValue(QStringLiteral("name"), QStringLiteral("Missing Id"));
        raw.setValue(QStringLiteral("host"), QStringLiteral("localhost"));
        raw.setValue(QStringLiteral("port"), 5432);
        raw.setValue(QStringLiteral("database"), QStringLiteral("gis"));
        raw.setValue(QStringLiteral("username"), QStringLiteral("alice"));

        raw.setArrayIndex(2);
        raw.setValue(QStringLiteral("id"), QStringLiteral("bad-port"));
        raw.setValue(QStringLiteral("name"), QStringLiteral("Bad Port"));
        raw.setValue(QStringLiteral("host"), QStringLiteral("localhost"));
        raw.setValue(QStringLiteral("port"), 70000);
        raw.setValue(QStringLiteral("database"), QStringLiteral("gis"));
        raw.setValue(QStringLiteral("username"), QStringLiteral("alice"));

        raw.setArrayIndex(3);
        raw.setValue(QStringLiteral("id"), QStringLiteral("default-port"));
        raw.setValue(QStringLiteral("name"), QStringLiteral("Default Port"));
        raw.setValue(QStringLiteral("host"), QStringLiteral("localhost"));
        raw.setValue(QStringLiteral("database"), QStringLiteral("gis"));
        raw.setValue(QStringLiteral("username"), QStringLiteral("alice"));

        raw.endArray();
        raw.sync();
    }

    BrowserSettings settings(mIni);
    const QVector<PostgresConnectionProfile> profiles = settings.postgresProfiles();
    QCOMPARE(profiles.size(), 2);
    QCOMPARE(profiles.at(0).id, QStringLiteral("valid"));
    QCOMPARE(profiles.at(1).id, QStringLiteral("default-port"));
    QCOMPARE(profiles.at(1).port, 5432);
}

void TestBrowserSettings::recentPathsNormalizeDedupeAndLimit()
{
    BrowserSettings settings(mIni);
    const QString p1 = mTempDir.filePath(QStringLiteral("one.sqlite"));
    const QString p2 = mTempDir.filePath(QStringLiteral("two.sqlite"));
    const QString expected1 = QDir::cleanPath(QFileInfo(p1).absoluteFilePath());
    const QString expected2 = QDir::cleanPath(QFileInfo(p2).absoluteFilePath());

    settings.addRecentSqlitePath(p1);
    settings.addRecentSqlitePath(p2);
    QCOMPARE(settings.recentSqlitePaths(), (QStringList{ expected2, expected1 }));

    settings.addRecentSqlitePath(p2);
    QCOMPARE(settings.recentSqlitePaths(), (QStringList{ expected2, expected1 }));

    settings.addRecentSqlitePath(p1);
    QCOMPARE(settings.recentSqlitePaths(), (QStringList{ expected1, expected2 }));

    settings.removeRecentSqlitePath(p2);
    QCOMPARE(settings.recentSqlitePaths(), (QStringList{ expected1 }));

    for (int i = 0; i < 25; ++i)
        settings.addRecentSqlitePath(mTempDir.filePath(QStringLiteral("db%1.sqlite").arg(i)));

    const QStringList paths = settings.recentSqlitePaths();
    QCOMPARE(paths.size(), 20);
    QCOMPARE(paths.first(), QDir::cleanPath(mTempDir.filePath(QStringLiteral("db24.sqlite"))));
    QCOMPARE(paths.last(), QDir::cleanPath(mTempDir.filePath(QStringLiteral("db5.sqlite"))));

    BrowserSettings reopened(mIni);
    QCOMPARE(reopened.recentSqlitePaths(), paths);
}

void TestBrowserSettings::noPasswordKeysAreWritten()
{
    BrowserSettings settings(mIni);
    PostgresConnectionProfile profile;
    profile.id = QStringLiteral("id-password-check");
    profile.name = QStringLiteral("No Password");
    profile.host = QStringLiteral("localhost");
    profile.port = 5432;
    profile.database = QStringLiteral("gis");
    profile.userName = QStringLiteral("alice");
    QVERIFY(settings.savePostgresProfile(profile));
    settings.addRecentSqlitePath(mTempDir.filePath(QStringLiteral("secret.sqlite")));

    QSettings raw(mIni, QSettings::IniFormat);
    const QStringList keys = raw.allKeys();
    QVERIFY(!keys.isEmpty());
    for (const QString &key : keys)
        QVERIFY2(!key.toLower().contains(QStringLiteral("password")), qPrintable(key));
}

QTEST_GUILESS_MAIN(TestBrowserSettings)

#include "tst_browsersettings.moc"
```

在 `tests/CMakeLists.txt` 的 `tst_attributes` 块之后、GEOS 块之前加入：

```cmake
qt_add_executable(tst_browsersettings
    tst_browsersettings.cpp
    ${CMAKE_SOURCE_DIR}/src/app/browser/browsersettings.cpp)
target_include_directories(tst_browsersettings PRIVATE ${CMAKE_SOURCE_DIR}/src/app)
target_link_libraries(tst_browsersettings PRIVATE Qt6::Test)
add_test(NAME tst_browsersettings COMMAND tst_browsersettings)
```

- [ ] **Step 2: 运行测试，确认失败**

Run: `scripts\build.bat debug`

Expected: FAIL，`browser/browsersettings.h` 不存在。

- [ ] **Step 3: 实现 BrowserSettings**

创建 `src/app/browser/browsersettings.h`：

```cpp
#pragma once

#include <QtCore/QString>
#include <QtCore/QStringList>
#include <QtCore/QVector>

#include <memory>

class QSettings;

namespace app {

struct PostgresConnectionProfile
{
    QString id;
    QString name;
    QString host = QStringLiteral("localhost");
    int port = 5432;
    QString database;
    QString userName;
};

class BrowserSettings
{
public:
    explicit BrowserSettings(const QString &iniFile = QString());
    ~BrowserSettings();

    BrowserSettings(const BrowserSettings &) = delete;
    BrowserSettings &operator=(const BrowserSettings &) = delete;

    QVector<PostgresConnectionProfile> postgresProfiles() const;
    bool savePostgresProfile(const PostgresConnectionProfile &profile);
    bool removePostgresProfile(const QString &id);
    bool hasPostgresProfileName(const QString &name,
                                const QString &exceptId = QString()) const;

    QStringList recentSqlitePaths() const;
    void addRecentSqlitePath(const QString &path);
    void removeRecentSqlitePath(const QString &path);

private:
    static bool isValidProfile(const PostgresConnectionProfile &profile);
    static QString normalizedPath(const QString &path);
    bool writeProfiles(const QVector<PostgresConnectionProfile> &profiles);
    void writeRecentPaths(const QStringList &paths);

    std::unique_ptr<QSettings> mSettings;
};

} // namespace app
```

创建 `src/app/browser/browsersettings.cpp`：

```cpp
#include "browser/browsersettings.h"

#include <QDir>
#include <QFileInfo>
#include <QSettings>
#include <QVariant>

#include <algorithm>
#include <utility>

namespace app {

namespace {

const QString kConnectionsKey = QStringLiteral("browser/postgres/connections");
const QString kRecentKey = QStringLiteral("browser/sqlite/recent");
constexpr int kMaxRecentPaths = 20;

} // namespace

BrowserSettings::BrowserSettings(const QString &iniFile)
    : mSettings(iniFile.isEmpty()
                    ? std::make_unique<QSettings>()
                    : std::make_unique<QSettings>(iniFile, QSettings::IniFormat))
{
}

BrowserSettings::~BrowserSettings() = default;

bool BrowserSettings::isValidProfile(const PostgresConnectionProfile &profile)
{
    return !profile.id.trimmed().isEmpty()
        && !profile.name.trimmed().isEmpty()
        && !profile.host.trimmed().isEmpty()
        && profile.port >= 1
        && profile.port <= 65535
        && !profile.database.trimmed().isEmpty()
        && !profile.userName.trimmed().isEmpty();
}

QVector<PostgresConnectionProfile> BrowserSettings::postgresProfiles() const
{
    QVector<PostgresConnectionProfile> profiles;
    const int size = mSettings->beginReadArray(kConnectionsKey);
    for (int i = 0; i < size; ++i) {
        mSettings->setArrayIndex(i);
        PostgresConnectionProfile profile;
        profile.id = mSettings->value(QStringLiteral("id")).toString().trimmed();
        profile.name = mSettings->value(QStringLiteral("name")).toString().trimmed();
        profile.host = mSettings->value(QStringLiteral("host")).toString().trimmed();
        profile.port = mSettings->value(QStringLiteral("port"), 5432).toInt();
        profile.database = mSettings->value(QStringLiteral("database")).toString().trimmed();
        profile.userName = mSettings->value(QStringLiteral("username")).toString().trimmed();
        if (isValidProfile(profile))
            profiles.append(profile);
    }
    mSettings->endArray();
    return profiles;
}

bool BrowserSettings::writeProfiles(const QVector<PostgresConnectionProfile> &profiles)
{
    mSettings->remove(kConnectionsKey);
    mSettings->beginWriteArray(kConnectionsKey, profiles.size());
    for (int i = 0; i < profiles.size(); ++i) {
        const PostgresConnectionProfile &profile = profiles.at(i);
        mSettings->setArrayIndex(i);
        mSettings->setValue(QStringLiteral("id"), profile.id.trimmed());
        mSettings->setValue(QStringLiteral("name"), profile.name.trimmed());
        mSettings->setValue(QStringLiteral("host"), profile.host.trimmed());
        mSettings->setValue(QStringLiteral("port"), profile.port);
        mSettings->setValue(QStringLiteral("database"), profile.database.trimmed());
        mSettings->setValue(QStringLiteral("username"), profile.userName.trimmed());
    }
    mSettings->endArray();
    mSettings->sync();
    return mSettings->status() == QSettings::NoError;
}

bool BrowserSettings::savePostgresProfile(const PostgresConnectionProfile &profile)
{
    PostgresConnectionProfile normalized = profile;
    normalized.id = profile.id.trimmed();
    normalized.name = profile.name.trimmed();
    normalized.host = profile.host.trimmed();
    normalized.database = profile.database.trimmed();
    normalized.userName = profile.userName.trimmed();
    if (!isValidProfile(normalized))
        return false;

    QVector<PostgresConnectionProfile> profiles = postgresProfiles();
    bool replaced = false;
    for (PostgresConnectionProfile &existing : profiles) {
        if (existing.id == normalized.id) {
            existing = normalized;
            replaced = true;
            break;
        }
    }
    if (!replaced)
        profiles.append(normalized);
    return writeProfiles(profiles);
}

bool BrowserSettings::removePostgresProfile(const QString &id)
{
    QVector<PostgresConnectionProfile> profiles = postgresProfiles();
    const auto it = std::find_if(profiles.begin(), profiles.end(),
                                 [&id](const PostgresConnectionProfile &profile) {
                                     return profile.id == id;
                                 });
    if (it == profiles.end())
        return false;
    profiles.erase(it);
    return writeProfiles(profiles);
}

bool BrowserSettings::hasPostgresProfileName(const QString &name,
                                             const QString &exceptId) const
{
    const QString normalized = name.trimmed();
    if (normalized.isEmpty())
        return false;
    for (const PostgresConnectionProfile &profile : postgresProfiles()) {
        if (profile.id == exceptId)
            continue;
        if (profile.name.compare(normalized, Qt::CaseInsensitive) == 0)
            return true;
    }
    return false;
}

QString BrowserSettings::normalizedPath(const QString &path)
{
    const QString native = QDir::fromNativeSeparators(path.trimmed());
    if (native.isEmpty())
        return QString();
    return QDir::cleanPath(QFileInfo(native).absoluteFilePath());
}

QStringList BrowserSettings::recentSqlitePaths() const
{
    QStringList result;
    for (const QString &raw : mSettings->value(kRecentKey).toStringList()) {
        const QString path = normalizedPath(raw);
        if (path.isEmpty())
            continue;
        bool duplicate = false;
        for (const QString &existing : std::as_const(result)) {
            if (existing.compare(path, Qt::CaseInsensitive) == 0) {
                duplicate = true;
                break;
            }
        }
        if (!duplicate)
            result.append(path);
        if (result.size() >= kMaxRecentPaths)
            break;
    }
    return result;
}

void BrowserSettings::writeRecentPaths(const QStringList &paths)
{
    mSettings->setValue(kRecentKey, paths);
    mSettings->sync();
}

void BrowserSettings::addRecentSqlitePath(const QString &path)
{
    const QString normalized = normalizedPath(path);
    if (normalized.isEmpty())
        return;

    QStringList updated;
    updated.append(normalized);
    for (const QString &existing : recentSqlitePaths()) {
        if (existing.compare(normalized, Qt::CaseInsensitive) == 0)
            continue;
        updated.append(existing);
        if (updated.size() >= kMaxRecentPaths)
            break;
    }
    writeRecentPaths(updated);
}

void BrowserSettings::removeRecentSqlitePath(const QString &path)
{
    const QString normalized = normalizedPath(path);
    if (normalized.isEmpty())
        return;

    QStringList updated;
    for (const QString &existing : recentSqlitePaths()) {
        if (existing.compare(normalized, Qt::CaseInsensitive) != 0)
            updated.append(existing);
    }
    writeRecentPaths(updated);
}

} // namespace app
```

- [ ] **Step 4: 运行测试，确认通过**

Run: `scripts\build.bat debug`

Run: `ctest --preset ninja-debug -R tst_browsersettings --output-on-failure`

Expected: PASS。

- [ ] **Step 5: 提交**

```bash
git add src/app/browser/browsersettings.h src/app/browser/browsersettings.cpp tests/tst_browsersettings.cpp tests/CMakeLists.txt
git commit -m "feat(app): 增加 Browser 设置存储"
```

---

## Task 5: BrowserWorker

**Files:**
- Create: `src/app/browser/browserworker.h`
- Create: `src/app/browser/browserworker.cpp`
- Create: `tests/tst_browserworker.cpp`
- Modify: `tests/CMakeLists.txt`

**Interfaces:**
- Consumes: Task 3 的 SQLite Catalog 测试夹具；`DataProviderRegistry::instance()`；`DataSourceURI`。
- Produces:
  - `app::PostgresCatalogRequest`、`app::SqliteCatalogRequest`、`app::TableMetadataRequest`
  - `app::BrowserField`、`app::BrowserTableMetadata`
  - `BrowserWorker::listPostgres(quint64, const PostgresCatalogRequest &)`
  - `BrowserWorker::listSqlite(quint64, const SqliteCatalogRequest &)`
  - `BrowserWorker::loadTableMetadata(quint64, const TableMetadataRequest &)`
  - 信号 `postgresLayersListed`、`sqliteLayersListed`、`tableMetadataLoaded`

- [ ] **Step 1: 写失败测试**

创建 `tests/tst_browserworker.cpp`：

```cpp
#include "browser/browserworker.h"
#include "support/spatialitefixture.h"

#include "io/provider/DataProviderCatalog.h"

#include <QTemporaryDir>
#include <QtTest>

using namespace app;
using namespace core;

class TestBrowserWorker : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase();
    void sqliteListing();
    void sqliteTableMetadata();
    void unknownProvider();
    void postgresValidationDoesNotLeakPassword();

private:
    QTemporaryDir mTempDir;
    QString mFixture;
    QString mProbeError;
};

void TestBrowserWorker::initTestCase()
{
    QVERIFY(mTempDir.isValid());
    if (!test_support::probeSpatialite(&mProbeError))
        QSKIP(qPrintable(mProbeError));

    mFixture = mTempDir.filePath(QStringLiteral("worker.sqlite"));
    QString error;
    QVERIFY2(test_support::createSpatialiteFixture(mFixture, &error), qPrintable(error));
}

void TestBrowserWorker::sqliteListing()
{
    BrowserWorker worker;
    QSignalSpy spy(&worker, &BrowserWorker::sqliteLayersListed);

    SqliteCatalogRequest request;
    request.path = mFixture;
    worker.listSqlite(7, request);

    QCOMPARE(spy.count(), 1);
    const QList<QVariant> args = spy.takeFirst();
    QCOMPARE(args.at(0).toULongLong(), quint64(7));
    QCOMPARE(args.at(2).toString(), QString());

    const auto layers = args.at(1).value<QVector<core::DataProviderLayerInfo>>();
    QCOMPARE(layers.size(), 3);
    QStringList names;
    for (const auto &layer : layers)
        names.append(layer.name);
    names.sort();
    QCOMPARE(names, (QStringList{ QStringLiteral("nokey"),
                                  QStringLiteral("parcels"),
                                  QStringLiteral("roads") }));
}

void TestBrowserWorker::sqliteTableMetadata()
{
    BrowserWorker worker;
    QSignalSpy spy(&worker, &BrowserWorker::tableMetadataLoaded);

    TableMetadataRequest request;
    request.providerKey = QStringLiteral("sqlite");
    request.path = mFixture;
    request.layer = QStringLiteral("roads");
    request.geometryColumn = QStringLiteral("geom");
    request.keyColumn = QStringLiteral("fid");
    worker.loadTableMetadata(11, request);

    QCOMPARE(spy.count(), 1);
    const QList<QVariant> args = spy.takeFirst();
    QCOMPARE(args.at(0).toULongLong(), quint64(11));

    const auto layer = args.at(1).value<core::DataProviderLayerInfo>();
    QCOMPARE(layer.name, QStringLiteral("roads"));
    QCOMPARE(layer.wkbType, WkbType::LineString);
    QCOMPARE(layer.crs.authId(), QStringLiteral("EPSG:4326"));

    const auto metadata = args.at(2).value<BrowserTableMetadata>();
    QVERIFY2(metadata.error.isEmpty(), qPrintable(metadata.error));
    QCOMPARE(metadata.wkbTypeName, QStringLiteral("LineString"));
    QCOMPARE(metadata.crsAuthId, QStringLiteral("EPSG:4326"));
    QCOMPARE(metadata.fields.size(), 3);
    QCOMPARE(metadata.fields.at(0).name, QStringLiteral("name"));
    QCOMPARE(metadata.fields.at(0).typeName, QStringLiteral("string"));
    QCOMPARE(metadata.fields.at(1).name, QStringLiteral("lanes"));
    QCOMPARE(metadata.fields.at(1).typeName, QStringLiteral("int64"));
    QCOMPARE(metadata.fields.at(2).name, QStringLiteral("built"));
    QCOMPARE(metadata.fields.at(2).typeName, QStringLiteral("datetime"));
}

void TestBrowserWorker::unknownProvider()
{
    BrowserWorker worker;
    QSignalSpy spy(&worker, &BrowserWorker::tableMetadataLoaded);

    TableMetadataRequest request;
    request.providerKey = QStringLiteral("oracle");
    request.layer = QStringLiteral("roads");
    worker.loadTableMetadata(3, request);

    QCOMPARE(spy.count(), 1);
    const QList<QVariant> args = spy.takeFirst();
    QCOMPARE(args.at(0).toULongLong(), quint64(3));
    const auto metadata = args.at(2).value<BrowserTableMetadata>();
    QVERIFY(!metadata.error.isEmpty());
    QVERIFY(metadata.error.contains(QStringLiteral("oracle")));
}

void TestBrowserWorker::postgresValidationDoesNotLeakPassword()
{
    BrowserWorker worker;
    QSignalSpy spy(&worker, &BrowserWorker::postgresLayersListed);

    PostgresCatalogRequest request;
    request.host = QStringLiteral("localhost");
    request.port = 5432;
    request.database.clear();
    request.userName = QStringLiteral("alice");
    request.password = QStringLiteral("topsecret");
    worker.listPostgres(5, request);

    QCOMPARE(spy.count(), 1);
    const QList<QVariant> args = spy.takeFirst();
    QCOMPARE(args.at(0).toULongLong(), quint64(5));
    QVERIFY(args.at(1).value<QVector<core::DataProviderLayerInfo>>().isEmpty());
    const QString error = args.at(2).toString();
    QVERIFY(!error.isEmpty());
    QVERIFY(!error.contains(QStringLiteral("topsecret")));
}

QTEST_GUILESS_MAIN(TestBrowserWorker)

#include "tst_browserworker.moc"
```

在 `tests/CMakeLists.txt` 的 SQLite 条件块中追加：

```cmake
    qt_add_executable(tst_browserworker
        tst_browserworker.cpp
        ${CMAKE_SOURCE_DIR}/src/app/browser/browserworker.cpp)
    target_include_directories(tst_browserworker PRIVATE ${CMAKE_SOURCE_DIR}/src/app)
    target_link_libraries(tst_browserworker PRIVATE osm_core Qt6::Test SQLite3::SQLite3)
    add_test(NAME tst_browserworker COMMAND tst_browserworker)
```

- [ ] **Step 2: 运行测试，确认失败**

Run: `scripts\build.bat debug`

Expected: FAIL，`browser/browserworker.h` 不存在。

- [ ] **Step 3: 实现 BrowserWorker**

创建 `src/app/browser/browserworker.h`：

```cpp
#pragma once

#include "io/provider/DataProviderCatalog.h"

#include <QtCore/QObject>
#include <QtCore/QString>
#include <QtCore/QVector>

namespace app {

struct PostgresCatalogRequest
{
    QString host;
    int port = 5432;
    QString database;
    QString userName;
    QString password;
};

struct SqliteCatalogRequest
{
    QString path;
};

struct TableMetadataRequest
{
    QString providerKey;
    QString host;
    int port = 5432;
    QString database;
    QString userName;
    QString password;
    QString path;
    QString schema;
    QString layer;
    QString geometryColumn;
    QString keyColumn;
};

struct BrowserField
{
    QString name;
    QString typeName;
};

struct BrowserTableMetadata
{
    QVector<BrowserField> fields;
    QString wkbTypeName;
    QString crsAuthId;
    QString error;
};

} // namespace app

Q_DECLARE_METATYPE(app::PostgresCatalogRequest)
Q_DECLARE_METATYPE(app::SqliteCatalogRequest)
Q_DECLARE_METATYPE(app::TableMetadataRequest)
Q_DECLARE_METATYPE(app::BrowserTableMetadata)

namespace app {

class BrowserWorker : public QObject
{
    Q_OBJECT

public:
    explicit BrowserWorker(QObject *parent = nullptr);

public slots:
    void listPostgres(quint64 requestId, const PostgresCatalogRequest &request);
    void listSqlite(quint64 requestId, const SqliteCatalogRequest &request);
    void loadTableMetadata(quint64 requestId, const TableMetadataRequest &request);

signals:
    void postgresLayersListed(quint64 requestId,
                              const QVector<core::DataProviderLayerInfo> &layers,
                              const QString &error);
    void sqliteLayersListed(quint64 requestId,
                            const QVector<core::DataProviderLayerInfo> &layers,
                            const QString &error);
    void tableMetadataLoaded(quint64 requestId,
                             const core::DataProviderLayerInfo &layer,
                             const app::BrowserTableMetadata &metadata);
};

} // namespace app
```

创建 `src/app/browser/browserworker.cpp`：

```cpp
#include "browser/browserworker.h"

#include "io/provider/DataSourceURI.h"
#include "io/provider/DataProviderRegistry.h"

#include <QUrl>

namespace app {

namespace {

core::DataSourceURI makePostgresUri(const QString &host, int port, const QString &database,
                                    const QString &userName, const QString &password)
{
    QUrl url;
    url.setScheme(QStringLiteral("postgresql"));
    url.setHost(host);
    url.setPort(port);
    url.setPath(QLatin1Char('/') + database);
    if (!userName.isEmpty())
        url.setUserName(userName);
    if (!password.isEmpty())
        url.setPassword(password);
    return core::DataSourceURI(url.toString(QUrl::FullyEncoded));
}

core::DataSourceURI makeSqliteUri(const QString &path)
{
    QUrl url = QUrl::fromLocalFile(path);
    url.setScheme(QStringLiteral("sqlite"));
    return core::DataSourceURI(url.toString(QUrl::FullyEncoded));
}

bool isPostgresProviderKey(const QString &key)
{
    return key == QLatin1String("postgresql") || key == QLatin1String("postgres");
}

core::DataProviderLayerInfo layerFromRequest(const TableMetadataRequest &request)
{
    core::DataProviderLayerInfo layer;
    layer.schema = request.schema;
    layer.name = request.layer;
    layer.geometryColumn = request.geometryColumn;
    layer.keyColumn = request.keyColumn;
    return layer;
}

} // namespace

BrowserWorker::BrowserWorker(QObject *parent)
    : QObject(parent)
{
    qRegisterMetaType<core::DataProviderLayerInfo>();
    qRegisterMetaType<QVector<core::DataProviderLayerInfo>>();
    qRegisterMetaType<PostgresCatalogRequest>();
    qRegisterMetaType<SqliteCatalogRequest>();
    qRegisterMetaType<TableMetadataRequest>();
    qRegisterMetaType<BrowserTableMetadata>();
}

void BrowserWorker::listPostgres(quint64 requestId,
                                 const PostgresCatalogRequest &request)
{
    QVector<core::DataProviderLayerInfo> layers;
    QString error;
    const core::DataSourceURI uri = makePostgresUri(
        request.host, request.port, request.database, request.userName, request.password);
    const auto catalog = core::DataProviderRegistry::instance().createCatalog(uri, &error);
    if (catalog && !catalog->listLayers(&layers, &error))
        layers.clear();
    emit postgresLayersListed(requestId, layers, error);
}

void BrowserWorker::listSqlite(quint64 requestId,
                               const SqliteCatalogRequest &request)
{
    QVector<core::DataProviderLayerInfo> layers;
    QString error;
    const core::DataSourceURI uri = makeSqliteUri(request.path);
    const auto catalog = core::DataProviderRegistry::instance().createCatalog(uri, &error);
    if (catalog && !catalog->listLayers(&layers, &error))
        layers.clear();
    emit sqliteLayersListed(requestId, layers, error);
}

void BrowserWorker::loadTableMetadata(quint64 requestId,
                                      const TableMetadataRequest &request)
{
    core::DataProviderLayerInfo layer = layerFromRequest(request);
    BrowserTableMetadata metadata;

    const QString providerKey = request.providerKey.trimmed().toLower();
    const core::DataProviderRegistry &registry = core::DataProviderRegistry::instance();
    if (!registry.contains(providerKey)) {
        metadata.error = QStringLiteral("未知的数据源类型: %1").arg(providerKey);
        emit tableMetadataLoaded(requestId, layer, metadata);
        return;
    }

    core::DataSourceURI uri;
    if (isPostgresProviderKey(providerKey)) {
        uri = makePostgresUri(request.host, request.port, request.database,
                              request.userName, request.password);
        if (!request.schema.isEmpty())
            uri.setParam(QStringLiteral("schema"), request.schema);
    } else if (providerKey == QLatin1String("sqlite")) {
        uri = makeSqliteUri(request.path);
    } else {
        metadata.error = QStringLiteral("未知的数据源类型: %1").arg(providerKey);
        emit tableMetadataLoaded(requestId, layer, metadata);
        return;
    }

    uri.setParam(QStringLiteral("layer"), request.layer);
    if (!request.geometryColumn.isEmpty())
        uri.setParam(QStringLiteral("geometry"), request.geometryColumn);
    if (!request.keyColumn.isEmpty())
        uri.setParam(QStringLiteral("key"), request.keyColumn);

    QString error;
    const auto provider = registry.createProvider(uri, &error);
    if (!provider) {
        metadata.error = error;
        emit tableMetadataLoaded(requestId, layer, metadata);
        return;
    }

    const core::Fields fields = provider->fields();
    for (int i = 0; i < fields.size(); ++i) {
        BrowserField field;
        field.name = fields.at(i).name();
        field.typeName = core::fieldTypeName(fields.at(i).type());
        metadata.fields.append(field);
    }
    metadata.wkbTypeName = core::wkbTypeName(provider->wkbType());
    metadata.crsAuthId = provider->crs().authId();
    layer.wkbType = provider->wkbType();
    layer.crs = provider->crs();
    provider->close();

    emit tableMetadataLoaded(requestId, layer, metadata);
}

} // namespace app
```

- [ ] **Step 4: 运行测试，确认通过**

Run: `scripts\build.bat debug`

Run: `ctest --preset ninja-debug -R tst_browserworker --output-on-failure`

Expected: PASS；找不到 SpatiaLite 时整个测试 QSKIP。

- [ ] **Step 5: 提交**

```bash
git add src/app/browser/browserworker.h src/app/browser/browserworker.cpp tests/tst_browserworker.cpp tests/CMakeLists.txt
git commit -m "feat(app): 增加 Browser 异步目录查询"
```

---

## Task 6: PostgreSQL 连接对话框

**Files:**
- Create: `src/app/ui/dialogs/postgresconnectiondialog.h`
- Create: `src/app/ui/dialogs/postgresconnectiondialog.cpp`
- Create: `tests/tst_browser.cpp`（本任务先放对话框测试，Task 7 扩展）
- Modify: `tests/CMakeLists.txt`

**Interfaces:**
- Consumes: Task 4 的 `BrowserSettings` / `PostgresConnectionProfile`。
- Produces:
  - `PostgresConnectionDialog(const BrowserSettings &, const PostgresConnectionProfile * = nullptr, QWidget * = nullptr)`
  - `profile() const`
  - `password() const`
  - `bool buildProfile(PostgresConnectionProfile *, QString *) const`
  - objectName：`ConnectionNameEdit`、`HostEdit`、`PortSpin`、`DatabaseEdit`、`UserEdit`、`PasswordEdit`

- [ ] **Step 1: 写失败测试**

创建 `tests/tst_browser.cpp`：

```cpp
#include "browser/browsersettings.h"
#include "ui/dialogs/postgresconnectiondialog.h"

#include <QFile>
#include <QLineEdit>
#include <QSpinBox>
#include <QTemporaryDir>
#include <QtTest>

using namespace app;

class TestBrowser : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase();
    void init();

    void dialogValidationAndAutoName();
    void dialogDuplicateNameRejected();
    void dialogEditKeepsId();

private:
    QTemporaryDir mTempDir;
    QString mIni;
};

void TestBrowser::initTestCase()
{
    QVERIFY(mTempDir.isValid());
    mIni = mTempDir.filePath(QStringLiteral("browser.ini"));
}

void TestBrowser::init()
{
    QFile::remove(mIni);
}

void TestBrowser::dialogValidationAndAutoName()
{
    BrowserSettings settings(mIni);
    PostgresConnectionDialog dialog(settings);

    auto *name = dialog.findChild<QLineEdit *>(QStringLiteral("ConnectionNameEdit"));
    auto *host = dialog.findChild<QLineEdit *>(QStringLiteral("HostEdit"));
    auto *port = dialog.findChild<QSpinBox *>(QStringLiteral("PortSpin"));
    auto *database = dialog.findChild<QLineEdit *>(QStringLiteral("DatabaseEdit"));
    auto *user = dialog.findChild<QLineEdit *>(QStringLiteral("UserEdit"));
    auto *password = dialog.findChild<QLineEdit *>(QStringLiteral("PasswordEdit"));
    QVERIFY(name && host && port && database && user && password);

    QCOMPARE(host->text(), QStringLiteral("localhost"));
    QCOMPARE(port->value(), 5432);

    QString error;
    PostgresConnectionProfile profile;
    QVERIFY(!dialog.buildProfile(&profile, &error));
    QVERIFY(!error.isEmpty());

    database->setText(QStringLiteral("gis"));
    user->setText(QStringLiteral("alice"));
    password->setText(QStringLiteral("secret"));
    QVERIFY2(dialog.buildProfile(&profile, &error), qPrintable(error));
    QVERIFY(error.isEmpty());
    QCOMPARE(profile.name, QStringLiteral("alice@localhost:5432/gis"));
    QCOMPARE(profile.id, QString());
    QCOMPARE(profile.host, QStringLiteral("localhost"));
    QCOMPARE(profile.port, 5432);
    QCOMPARE(profile.database, QStringLiteral("gis"));
    QCOMPARE(profile.userName, QStringLiteral("alice"));
    QCOMPARE(dialog.password(), QStringLiteral("secret"));

    dialog.accept();
    QVERIFY(!dialog.profile().id.isEmpty());
    QCOMPARE(dialog.profile().name, QStringLiteral("alice@localhost:5432/gis"));
    QCOMPARE(dialog.profile().host, QStringLiteral("localhost"));
    QCOMPARE(dialog.profile().database, QStringLiteral("gis"));
    QCOMPARE(dialog.profile().userName, QStringLiteral("alice"));
}

void TestBrowser::dialogDuplicateNameRejected()
{
    BrowserSettings settings(mIni);
    PostgresConnectionProfile existing;
    existing.id = QStringLiteral("existing");
    existing.name = QStringLiteral("alice@localhost:5432/gis");
    existing.host = QStringLiteral("localhost");
    existing.port = 5432;
    existing.database = QStringLiteral("gis");
    existing.userName = QStringLiteral("alice");
    QVERIFY(settings.savePostgresProfile(existing));

    PostgresConnectionDialog dialog(settings);
    auto *name = dialog.findChild<QLineEdit *>(QStringLiteral("ConnectionNameEdit"));
    auto *database = dialog.findChild<QLineEdit *>(QStringLiteral("DatabaseEdit"));
    auto *user = dialog.findChild<QLineEdit *>(QStringLiteral("UserEdit"));
    auto *password = dialog.findChild<QLineEdit *>(QStringLiteral("PasswordEdit"));
    QVERIFY(name && database && user && password);

    database->setText(QStringLiteral("gis"));
    user->setText(QStringLiteral("alice"));
    password->setText(QStringLiteral("secret"));
    name->setText(QStringLiteral("alice@localhost:5432/gis"));

    QString error;
    PostgresConnectionProfile profile;
    QVERIFY(!dialog.buildProfile(&profile, &error));
    QVERIFY(error.contains(QStringLiteral("已存在")));

    name->clear();
    database->setText(QStringLiteral("other"));
    error.clear();
    QVERIFY2(dialog.buildProfile(&profile, &error), qPrintable(error));
    QCOMPARE(profile.name, QStringLiteral("alice@localhost:5432/other"));

    database->setText(QStringLiteral("gis"));
    name->clear();
    error.clear();
    QVERIFY2(dialog.buildProfile(&profile, &error), qPrintable(error));
    QCOMPARE(profile.name, QStringLiteral("alice@localhost:5432/gis (2)"));
}

void TestBrowser::dialogEditKeepsId()
{
    BrowserSettings settings(mIni);
    PostgresConnectionProfile existing;
    existing.id = QStringLiteral("edit-id");
    existing.name = QStringLiteral("My DB");
    existing.host = QStringLiteral("old-host");
    existing.port = 5433;
    existing.database = QStringLiteral("gis");
    existing.userName = QStringLiteral("alice");
    QVERIFY(settings.savePostgresProfile(existing));

    PostgresConnectionDialog dialog(settings, &existing);
    auto *name = dialog.findChild<QLineEdit *>(QStringLiteral("ConnectionNameEdit"));
    auto *host = dialog.findChild<QLineEdit *>(QStringLiteral("HostEdit"));
    auto *port = dialog.findChild<QSpinBox *>(QStringLiteral("PortSpin"));
    auto *password = dialog.findChild<QLineEdit *>(QStringLiteral("PasswordEdit"));
    QVERIFY(name && host && port && password);

    QCOMPARE(name->text(), QStringLiteral("My DB"));
    QCOMPARE(host->text(), QStringLiteral("old-host"));
    QCOMPARE(port->value(), 5433);
    QVERIFY(password->text().isEmpty());

    host->setText(QStringLiteral("new-host"));
    QString error;
    PostgresConnectionProfile profile;
    QVERIFY2(dialog.buildProfile(&profile, &error), qPrintable(error));
    QCOMPARE(profile.id, QStringLiteral("edit-id"));
    QCOMPARE(profile.host, QStringLiteral("new-host"));
    QCOMPARE(profile.name, QStringLiteral("My DB"));

    dialog.accept();
    QCOMPARE(dialog.profile().id, QStringLiteral("edit-id"));
}

QTEST_MAIN(TestBrowser)

#include "tst_browser.moc"
```

在 `tests/CMakeLists.txt` 的 `tst_attributes` 块之后加入（Task 7 会扩展源文件列表）：

```cmake
qt_add_executable(tst_browser
    tst_browser.cpp
    ${CMAKE_SOURCE_DIR}/src/app/browser/browsersettings.cpp
    ${CMAKE_SOURCE_DIR}/src/app/ui/dialogs/postgresconnectiondialog.cpp)
target_include_directories(tst_browser PRIVATE ${CMAKE_SOURCE_DIR}/src/app)
target_link_libraries(tst_browser PRIVATE osm_core Qt6::Test Qt6::Widgets)
add_test(NAME tst_browser COMMAND tst_browser -platform offscreen)
```

- [ ] **Step 2: 运行测试，确认失败**

Run: `scripts\build.bat debug`

Expected: FAIL，`ui/dialogs/postgresconnectiondialog.h` 不存在。

- [ ] **Step 3: 实现对话框**

创建 `src/app/ui/dialogs/postgresconnectiondialog.h`：

```cpp
#pragma once

#include "browser/browsersettings.h"

#include <QDialog>

QT_BEGIN_NAMESPACE
class QLineEdit;
class QSpinBox;
QT_END_NAMESPACE

namespace app {

class PostgresConnectionDialog : public QDialog
{
    Q_OBJECT

public:
    explicit PostgresConnectionDialog(const BrowserSettings &settings,
                                      const PostgresConnectionProfile *existing = nullptr,
                                      QWidget *parent = nullptr);

    PostgresConnectionProfile profile() const;
    QString password() const;

    /// 供 accept() 与单元测试共用；成功时写入 *profile，失败时写入 *error。
    bool buildProfile(PostgresConnectionProfile *profile, QString *error) const;

    void accept() override;

private:
    QString suggestedName() const;

    const BrowserSettings *mSettings = nullptr;
    QString mExistingId;
    QLineEdit *mNameEdit = nullptr;
    QLineEdit *mHostEdit = nullptr;
    QSpinBox *mPortSpin = nullptr;
    QLineEdit *mDatabaseEdit = nullptr;
    QLineEdit *mUserEdit = nullptr;
    QLineEdit *mPasswordEdit = nullptr;
    PostgresConnectionProfile mProfile;
};

} // namespace app
```

创建 `src/app/ui/dialogs/postgresconnectiondialog.cpp`：

```cpp
#include "ui/dialogs/postgresconnectiondialog.h"

#include <QDialogButtonBox>
#include <QFormLayout>
#include <QLineEdit>
#include <QMessageBox>
#include <QSpinBox>
#include <QUuid>
#include <QVBoxLayout>

namespace app {

PostgresConnectionDialog::PostgresConnectionDialog(
    const BrowserSettings &settings, const PostgresConnectionProfile *existing, QWidget *parent)
    : QDialog(parent)
    , mSettings(&settings)
    , mExistingId(existing ? existing->id : QString())
{
    setWindowTitle(existing ? tr("编辑 PostgreSQL 连接") : tr("新建 PostgreSQL 连接"));
    setModal(true);

    mNameEdit = new QLineEdit(this);
    mNameEdit->setObjectName(QStringLiteral("ConnectionNameEdit"));
    mNameEdit->setPlaceholderText(tr("留空自动生成 user@host:port/db"));

    mHostEdit = new QLineEdit(this);
    mHostEdit->setObjectName(QStringLiteral("HostEdit"));
    mHostEdit->setText(QStringLiteral("localhost"));

    mPortSpin = new QSpinBox(this);
    mPortSpin->setObjectName(QStringLiteral("PortSpin"));
    mPortSpin->setRange(1, 65535);
    mPortSpin->setValue(5432);

    mDatabaseEdit = new QLineEdit(this);
    mDatabaseEdit->setObjectName(QStringLiteral("DatabaseEdit"));

    mUserEdit = new QLineEdit(this);
    mUserEdit->setObjectName(QStringLiteral("UserEdit"));

    mPasswordEdit = new QLineEdit(this);
    mPasswordEdit->setObjectName(QStringLiteral("PasswordEdit"));
    mPasswordEdit->setEchoMode(QLineEdit::Password);
    mPasswordEdit->setPlaceholderText(
        existing ? tr("留空则沿用本次运行已保存的密码") : tr("必填"));

    if (existing) {
        mNameEdit->setText(existing->name);
        mHostEdit->setText(existing->host);
        mPortSpin->setValue(existing->port);
        mDatabaseEdit->setText(existing->database);
        mUserEdit->setText(existing->userName);
    }

    auto *form = new QFormLayout;
    form->addRow(tr("连接名称"), mNameEdit);
    form->addRow(tr("主机"), mHostEdit);
    form->addRow(tr("端口"), mPortSpin);
    form->addRow(tr("数据库"), mDatabaseEdit);
    form->addRow(tr("用户名"), mUserEdit);
    form->addRow(tr("密码"), mPasswordEdit);

    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    connect(buttons, &QDialogButtonBox::accepted, this, &PostgresConnectionDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);

    auto *layout = new QVBoxLayout(this);
    layout->addLayout(form);
    layout->addWidget(buttons);
    resize(460, sizeHint().height());
}

PostgresConnectionProfile PostgresConnectionDialog::profile() const
{
    return mProfile;
}

QString PostgresConnectionDialog::password() const
{
    return mPasswordEdit->text();
}

QString PostgresConnectionDialog::suggestedName() const
{
    const QString base = QStringLiteral("%1@%2:%3/%4")
                             .arg(mUserEdit->text().trimmed(), mHostEdit->text().trimmed())
                             .arg(mPortSpin->value())
                             .arg(mDatabaseEdit->text().trimmed());
    if (!mSettings || !mSettings->hasPostgresProfileName(base, mExistingId))
        return base;

    for (int suffix = 2; ; ++suffix) {
        const QString candidate = QStringLiteral("%1 (%2)").arg(base).arg(suffix);
        if (!mSettings->hasPostgresProfileName(candidate, mExistingId))
            return candidate;
    }
}

bool PostgresConnectionDialog::buildProfile(PostgresConnectionProfile *profile,
                                            QString *error) const
{
    if (error)
        error->clear();
    if (!profile)
        return false;

    PostgresConnectionProfile result;
    result.id = mExistingId;
    result.host = mHostEdit->text().trimmed();
    result.port = mPortSpin->value();
    result.database = mDatabaseEdit->text().trimmed();
    result.userName = mUserEdit->text().trimmed();
    result.name = mNameEdit->text().trimmed();

    const auto fail = [error](const QString &message) {
        if (error)
            *error = message;
        return false;
    };

    if (result.host.isEmpty())
        return fail(tr("主机不能为空"));
    if (result.database.isEmpty())
        return fail(tr("数据库不能为空"));
    if (result.userName.isEmpty())
        return fail(tr("用户名不能为空"));

    if (result.name.isEmpty()) {
        if (!result.id.isEmpty())
            return fail(tr("连接名称不能为空"));
        result.name = suggestedName();
    } else if (mSettings && mSettings->hasPostgresProfileName(result.name, result.id)) {
        return fail(tr("连接名称已存在: %1").arg(result.name));
    }

    if (mExistingId.isEmpty() && mPasswordEdit->text().isEmpty())
        return fail(tr("请输入密码"));

    *profile = result;
    return true;
}

void PostgresConnectionDialog::accept()
{
    PostgresConnectionProfile result;
    QString error;
    if (!buildProfile(&result, &error)) {
        if (mSettings && !mNameEdit->text().trimmed().isEmpty()
            && mSettings->hasPostgresProfileName(mNameEdit->text().trimmed(), mExistingId)) {
            mNameEdit->setFocus();
            mNameEdit->selectAll();
        }
        QMessageBox::warning(this, tr("连接信息不完整"), error);
        return;
    }

    if (result.id.isEmpty())
        result.id = QUuid::createUuid().toString(QUuid::WithoutBraces);
    mProfile = result;
    QDialog::accept();
}

} // namespace app
```

- [ ] **Step 4: 运行测试，确认通过**

Run: `scripts\build.bat debug`

Run: `ctest --preset ninja-debug -R tst_browser --output-on-failure`

Expected: PASS（三个对话框用例）。

- [ ] **Step 5: 提交**

```bash
git add src/app/ui/dialogs/postgresconnectiondialog.h src/app/ui/dialogs/postgresconnectiondialog.cpp tests/tst_browser.cpp tests/CMakeLists.txt
git commit -m "feat(app): 增加 PostgreSQL 连接对话框"
```

---

## Task 7: BrowserDock 面板

**Files:**
- Create: `src/app/ui/docks/browserdock.h`
- Create: `src/app/ui/docks/browserdock.cpp`
- Modify: `tests/tst_browser.cpp`
- Modify: `tests/CMakeLists.txt`

**Interfaces:**
- Consumes: Task 4 的 `BrowserSettings`；Task 5 的 `BrowserWorker` 与请求/结果类型；Task 6 的 `PostgresConnectionDialog`；`makeIcon()`、`ThemeManager`。
- Produces:
  - `BrowserDock(QWidget * = nullptr, const QString &settingsFile = QString())`
  - `addSqliteDatabase(const QString &path)`
  - `errorOccurred(const QString &)` / `infoOccurred(const QString &)`
  - objectName `BrowserDock`、tree objectName `BrowserTree`
  - 内部请求信号：`postgresListRequested`、`sqliteListRequested`、`tableMetadataRequested`

- [ ] **Step 1: 扩展失败测试**

在 `tests/tst_browser.cpp` 顶部 include 区加入：

```cpp
#include "ui/docks/browserdock.h"

#include <QDir>
#include <QFileInfo>
#include <QTreeWidget>
```

在匿名命名空间（不存在则新建在 include 之后）加入：

```cpp
namespace {

QTreeWidgetItem *findTopLevelItem(QTreeWidget *tree, const QString &text)
{
    for (int i = 0; i < tree->topLevelItemCount(); ++i) {
        QTreeWidgetItem *item = tree->topLevelItem(i);
        if (item->text(0) == text)
            return item;
    }
    return nullptr;
}

} // namespace
```

在测试类 `private slots:` 中加入：

```cpp
    void rootsAndObjectNames();
    void postgresRootShowsSavedConnections();
    void addSqliteDatabaseAddsOnce();
```

实现：

```cpp
void TestBrowser::rootsAndObjectNames()
{
    BrowserDock dock(nullptr, mIni);
    QCOMPARE(dock.objectName(), QStringLiteral("BrowserDock"));
    QCOMPARE(dock.allowedAreas(), Qt::AllDockWidgetAreas);
    QVERIFY(dock.minimumWidth() >= 200);

    auto *tree = dock.findChild<QTreeWidget *>(QStringLiteral("BrowserTree"));
    QVERIFY(tree);
    QVERIFY(tree->isHeaderHidden());
    QVERIFY(findTopLevelItem(tree, QStringLiteral("PostgreSQL")));
    QVERIFY(findTopLevelItem(tree, QStringLiteral("SQLite")));
}

void TestBrowser::postgresRootShowsSavedConnections()
{
    BrowserSettings settings(mIni);
    PostgresConnectionProfile profile;
    profile.id = QStringLiteral("profile-1");
    profile.name = QStringLiteral("Profile A");
    profile.host = QStringLiteral("db.example");
    profile.port = 5432;
    profile.database = QStringLiteral("gis");
    profile.userName = QStringLiteral("alice");
    QVERIFY(settings.savePostgresProfile(profile));

    BrowserDock dock(nullptr, mIni);
    auto *tree = dock.findChild<QTreeWidget *>(QStringLiteral("BrowserTree"));
    QVERIFY(tree);
    QTreeWidgetItem *root = findTopLevelItem(tree, QStringLiteral("PostgreSQL"));
    QVERIFY(root);
    QCOMPARE(root->childCount(), 1);
    QTreeWidgetItem *connection = root->child(0);
    QCOMPARE(connection->text(0), QStringLiteral("Profile A"));
    QCOMPARE(connection->toolTip(0), QStringLiteral("alice@db.example:5432/gis"));
    QVERIFY(!connection->isExpanded());
}

void TestBrowser::addSqliteDatabaseAddsOnce()
{
    const QString path = mTempDir.filePath(QStringLiteral("browse.sqlite"));
    QFile file(path);
    QVERIFY(file.open(QIODevice::WriteOnly));
    file.write(QByteArrayLiteral("SQLite format 3\0"));
    file.close();

    BrowserDock dock(nullptr, mIni);
    auto *tree = dock.findChild<QTreeWidget *>(QStringLiteral("BrowserTree"));
    QVERIFY(tree);
    QTreeWidgetItem *root = findTopLevelItem(tree, QStringLiteral("SQLite"));
    QVERIFY(root);

    dock.addSqliteDatabase(path);
    QCOMPARE(root->childCount(), 1);
    QCOMPARE(root->child(0)->text(0),
             QDir::cleanPath(QFileInfo(path).absoluteFilePath()));

    BrowserSettings stored(mIni);
    QCOMPARE(stored.recentSqlitePaths().size(), 1);
    QCOMPARE(stored.recentSqlitePaths().first(),
             QDir::cleanPath(QFileInfo(path).absoluteFilePath()));

    dock.addSqliteDatabase(path);
    QCOMPARE(root->childCount(), 1);
}

void TestBrowser::addSqliteDatabaseRejectsMissingFile()
{
    BrowserDock dock(nullptr, mIni);
    QSignalSpy spy(&dock, &BrowserDock::errorOccurred);
    dock.addSqliteDatabase(mTempDir.filePath(QStringLiteral("missing.sqlite")));
    QCOMPARE(spy.count(), 1);
    QVERIFY(spy.first().at(0).toString().contains(QStringLiteral("不存在")));
}
```

同时在 `private slots:` 加入 `void addSqliteDatabaseRejectsMissingFile();` 声明。

修改 `tests/CMakeLists.txt` 中的 `tst_browser`（把 Task 6 的块整体替换为下面
内容，不要新增第二个同名目标）：

```cmake
qt_add_executable(tst_browser
    tst_browser.cpp
    ${CMAKE_SOURCE_DIR}/src/app/browser/browsersettings.cpp
    ${CMAKE_SOURCE_DIR}/src/app/browser/browserworker.cpp
    ${CMAKE_SOURCE_DIR}/src/app/ui/docks/browserdock.cpp
    ${CMAKE_SOURCE_DIR}/src/app/ui/dialogs/postgresconnectiondialog.cpp
    ${CMAKE_SOURCE_DIR}/src/app/ui/icons.cpp
    ${CMAKE_SOURCE_DIR}/src/app/ui/theme.cpp
    ${CMAKE_SOURCE_DIR}/src/app/ui/thememanager.cpp)
target_include_directories(tst_browser PRIVATE ${CMAKE_SOURCE_DIR}/src/app)
target_link_libraries(tst_browser PRIVATE osm_core Qt6::Test Qt6::Widgets)
if(WIN32)
    target_link_libraries(tst_browser PRIVATE psapi dwmapi)
endif()
add_test(NAME tst_browser COMMAND tst_browser -platform offscreen)
```

- [ ] **Step 2: 运行测试，确认失败**

Run: `scripts\build.bat debug`

Expected: FAIL，`ui/docks/browserdock.h` 不存在。

- [ ] **Step 3: 实现 BrowserDock 头文件**

创建 `src/app/ui/docks/browserdock.h`：

```cpp
#pragma once

#include "browser/browsersettings.h"
#include "browser/browserworker.h"

#include <QtCore/QHash>
#include <QtCore/QPoint>
#include <QtCore/QString>
#include <QtCore/QVector>
#include <QtWidgets/QDockWidget>

QT_BEGIN_NAMESPACE
class QThread;
class QTreeWidget;
class QTreeWidgetItem;
QT_END_NAMESPACE

namespace app {

class BrowserDock : public QDockWidget
{
    Q_OBJECT

public:
    explicit BrowserDock(QWidget *parent = nullptr,
                         const QString &settingsFile = QString());
    ~BrowserDock() override;

    void addSqliteDatabase(const QString &path);

signals:
    void errorOccurred(const QString &message);
    void infoOccurred(const QString &message);

    // 内部异步请求：BrowserDock → BrowserWorker
    void postgresListRequested(quint64 requestId,
                               const app::PostgresCatalogRequest &request);
    void sqliteListRequested(quint64 requestId,
                             const app::SqliteCatalogRequest &request);
    void tableMetadataRequested(quint64 requestId,
                                const app::TableMetadataRequest &request);

private:
    enum class NodeKind {
        Drive,
        Folder,
        SqliteFile,
        PostgresRoot,
        PostgresConnection,
        Schema,
        Table,
        Field,
        Info,
        Placeholder,
        Error
    };

    struct NodeData {
        NodeKind kind = NodeKind::Placeholder;
        QString iconKey;
        QString path;
        QString providerKey;
        QString connectionId;
        QString schema;
        QString layer;
        QString geometryColumn;
        QString keyColumn;
        core::DataProviderLayerInfo layerInfo;
        bool loaded = false;
        bool loading = false;
        bool missing = false;
    };

    void buildTree();
    void populatePostgresRoot();
    void populateSqliteRoot();
    void refreshIcons();

    void onItemExpanded(QTreeWidgetItem *item);
    void onItemDoubleClicked(QTreeWidgetItem *item, int column);
    void showContextMenu(const QPoint &position);

    void loadFolder(QTreeWidgetItem *item, const QString &path);
    void reloadFolder(QTreeWidgetItem *item);
    void startSqliteCatalog(QTreeWidgetItem *item, const QString &path);
    void reloadSqliteCatalog(QTreeWidgetItem *item);
    void startPostgresCatalog(QTreeWidgetItem *item,
                              const PostgresConnectionProfile &profile,
                              const QString &password);
    void refreshPostgresConnection(QTreeWidgetItem *item);
    void startTableMetadata(QTreeWidgetItem *item);
    void reloadTableMetadata(QTreeWidgetItem *item);

    void onPostgresLayersListed(quint64 requestId,
                                const QVector<core::DataProviderLayerInfo> &layers,
                                const QString &error);
    void onSqliteLayersListed(quint64 requestId,
                              const QVector<core::DataProviderLayerInfo> &layers,
                              const QString &error);
    void onTableMetadataLoaded(quint64 requestId,
                               const core::DataProviderLayerInfo &layer,
                               const app::BrowserTableMetadata &metadata);

    void createPostgresConnection();
    void editPostgresConnection(QTreeWidgetItem *item);
    void removePostgresConnection(QTreeWidgetItem *item);
    void addSqliteWithDialog();
    void removeSqliteEntry(QTreeWidgetItem *item);

    QTreeWidgetItem *makeItem(QTreeWidgetItem *parent, const QString &text,
                              const QString &iconKey, NodeKind kind,
                              const NodeData &data = NodeData());
    void clearChildren(QTreeWidgetItem *item);
    void forgetSubtree(QTreeWidgetItem *item);
    void addPlaceholder(QTreeWidgetItem *item);
    void addInfoChild(QTreeWidgetItem *item, const QString &message);
    void addErrorChild(QTreeWidgetItem *item, const QString &message);
    void applyIcon(QTreeWidgetItem *item);
    void applyTableTooltip(QTreeWidgetItem *item,
                           const core::DataProviderLayerInfo &layer);
    QString tableText(const core::DataProviderLayerInfo &layer,
                      const QHash<QString, int> &geometryCounts) const;

    bool findProfile(const QString &id, PostgresConnectionProfile *profile) const;
    QTreeWidgetItem *parentConnectionItem(QTreeWidgetItem *item) const;
    QTreeWidgetItem *topLevelItem(NodeKind kind) const;
    void addLayersUnderConnection(QTreeWidgetItem *item,
                                  const QVector<core::DataProviderLayerInfo> &layers);
    void addLayersUnderSqlite(QTreeWidgetItem *item,
                              const QVector<core::DataProviderLayerInfo> &layers);
    bool promptPassword(const PostgresConnectionProfile &profile, QString *password);
    void dropPendingFor(QTreeWidgetItem *item);
    void clearPending();

    BrowserSettings mSettings;
    QTreeWidget *mTree = nullptr;
    BrowserWorker *mWorker = nullptr;
    QThread *mThread = nullptr;
    QHash<QTreeWidgetItem *, NodeData> mNodes;
    QHash<quint64, QTreeWidgetItem *> mPending;
    QHash<quint64, QString> mPendingPasswords;
    QHash<QString, QString> mPasswords;
    quint64 mNextRequestId = 1;
};

} // namespace app
```

- [ ] **Step 4: 实现 BrowserDock 源文件**

创建 `src/app/ui/docks/browserdock.cpp`：

```cpp
#include "ui/docks/browserdock.h"

#include "io/provider/DataProviderRegistry.h"
#include "ui/dialogs/postgresconnectiondialog.h"
#include "ui/icons.h"
#include "ui/thememanager.h"

#include <QAbstractItemView>
#include <QAction>
#include <QColor>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QFrame>
#include <QIcon>
#include <QInputDialog>
#include <QLineEdit>
#include <QMap>
#include <QMenu>
#include <QMessageBox>
#include <QStorageInfo>
#include <QThread>
#include <QTreeWidget>

#include <algorithm>
#include <utility>

namespace app {

namespace {

bool isSqliteFile(const QFileInfo &info)
{
    const QString suffix = info.suffix().toLower();
    return suffix == QLatin1String("sqlite") || suffix == QLatin1String("sqlite3")
        || suffix == QLatin1String("db");
}

QString normalizedPath(const QString &path)
{
    return QDir::cleanPath(QFileInfo(QDir::fromNativeSeparators(path)).absoluteFilePath());
}

QString endpointText(const PostgresConnectionProfile &profile)
{
    return QStringLiteral("%1@%2:%3/%4")
        .arg(profile.userName, profile.host)
        .arg(profile.port)
        .arg(profile.database);
}

bool isPostgresProviderKey(const QString &key)
{
    return key == QLatin1String("postgresql") || key == QLatin1String("postgres");
}

} // namespace

BrowserDock::BrowserDock(QWidget *parent, const QString &settingsFile)
    : QDockWidget(tr("浏览器"), parent)
    , mSettings(settingsFile)
{
    setObjectName(QStringLiteral("BrowserDock"));
    setAllowedAreas(Qt::AllDockWidgetAreas);
    setMinimumWidth(200);

    mTree = new QTreeWidget(this);
    mTree->setObjectName(QStringLiteral("BrowserTree"));
    mTree->setHeaderHidden(true);
    mTree->setUniformRowHeights(true);
    mTree->setFrameShape(QFrame::NoFrame);
    mTree->setSelectionMode(QAbstractItemView::SingleSelection);
    mTree->setContextMenuPolicy(Qt::CustomContextMenu);
    mTree->setExpandsOnDoubleClick(true);
    setWidget(mTree);

    connect(mTree, &QTreeWidget::itemExpanded, this, &BrowserDock::onItemExpanded);
    connect(mTree, &QTreeWidget::itemDoubleClicked, this, &BrowserDock::onItemDoubleClicked);
    connect(mTree, &QWidget::customContextMenuRequested, this, &BrowserDock::showContextMenu);
    connect(&ThemeManager::instance(), &ThemeManager::themeChanged, this,
            &BrowserDock::refreshIcons);

    // 先确保内置 Provider/Catalog 完成惰性注册，再启动 worker 线程
    core::DataProviderRegistry::instance();

    mThread = new QThread(this);
    mWorker = new BrowserWorker;
    mWorker->moveToThread(mThread);
    connect(mThread, &QThread::finished, mWorker, &QObject::deleteLater);
    connect(this, &BrowserDock::postgresListRequested, mWorker,
            &BrowserWorker::listPostgres, Qt::QueuedConnection);
    connect(this, &BrowserDock::sqliteListRequested, mWorker,
            &BrowserWorker::listSqlite, Qt::QueuedConnection);
    connect(this, &BrowserDock::tableMetadataRequested, mWorker,
            &BrowserWorker::loadTableMetadata, Qt::QueuedConnection);
    connect(mWorker, &BrowserWorker::postgresLayersListed, this,
            &BrowserDock::onPostgresLayersListed, Qt::QueuedConnection);
    connect(mWorker, &BrowserWorker::sqliteLayersListed, this,
            &BrowserDock::onSqliteLayersListed, Qt::QueuedConnection);
    connect(mWorker, &BrowserWorker::tableMetadataLoaded, this,
            &BrowserDock::onTableMetadataLoaded, Qt::QueuedConnection);
    mThread->start();

    buildTree();
}

BrowserDock::~BrowserDock()
{
    if (mWorker)
        disconnect(mWorker, nullptr, this, nullptr);
    if (mThread) {
        mThread->quit();
        mThread->wait();
    }
}

QTreeWidgetItem *BrowserDock::makeItem(QTreeWidgetItem *parent, const QString &text,
                                       const QString &iconKey, NodeKind kind,
                                       const NodeData &data)
{
    auto *item = new QTreeWidgetItem;
    item->setText(0, text);
    NodeData copy = data;
    copy.kind = kind;
    copy.iconKey = iconKey;
    mNodes.insert(item, copy);
    if (parent)
        parent->addChild(item);
    else
        mTree->addTopLevelItem(item);
    applyIcon(item);
    return item;
}

void BrowserDock::clearChildren(QTreeWidgetItem *item)
{
    if (!item)
        return;
    const QList<QTreeWidgetItem *> children = item->takeChildren();
    for (QTreeWidgetItem *child : children) {
        forgetSubtree(child);
        delete child;
    }
}

void BrowserDock::forgetSubtree(QTreeWidgetItem *item)
{
    if (!item)
        return;
    for (int i = item->childCount() - 1; i >= 0; --i)
        forgetSubtree(item->child(i));
    mNodes.remove(item);
    for (auto it = mPending.begin(); it != mPending.end();) {
        if (it.value() == item) {
            mPendingPasswords.remove(it.key());
            it = mPending.erase(it);
        } else {
            ++it;
        }
    }
}

void BrowserDock::addPlaceholder(QTreeWidgetItem *item)
{
    NodeData data;
    data.kind = NodeKind::Placeholder;
    QTreeWidgetItem *placeholder =
        makeItem(item, tr("正在加载…"), QString(), NodeKind::Placeholder, data);
    placeholder->setFlags(placeholder->flags() & ~Qt::ItemIsEnabled);
}

void BrowserDock::addInfoChild(QTreeWidgetItem *item, const QString &message)
{
    NodeData data;
    data.kind = NodeKind::Info;
    QTreeWidgetItem *child =
        makeItem(item, message, QString(), NodeKind::Info, data);
    child->setFlags(child->flags() & ~Qt::ItemIsEnabled);
    child->setToolTip(0, message);
}

void BrowserDock::addErrorChild(QTreeWidgetItem *item, const QString &message)
{
    NodeData data;
    data.kind = NodeKind::Error;
    QTreeWidgetItem *child =
        makeItem(item, message, QStringLiteral("browser-error"), NodeKind::Error, data);
    child->setFlags(child->flags() & ~Qt::ItemIsEnabled);
    child->setToolTip(0, message);
}

void BrowserDock::applyIcon(QTreeWidgetItem *item)
{
    if (!item)
        return;
    const auto it = mNodes.constFind(item);
    if (it == mNodes.constEnd())
        return;
    if (it->iconKey.isEmpty()) {
        item->setIcon(0, QIcon());
        return;
    }

    const Theme &theme = ThemeManager::instance().theme();
    QColor color = theme.text0;
    if (it->kind == NodeKind::Error || it->iconKey == QLatin1String("browser-error"))
        color = theme.red;
    else if (it->kind == NodeKind::Info || it->kind == NodeKind::Placeholder)
        color = theme.text3;
    item->setIcon(0, makeIcon(it->iconKey, color, 16));
}

void BrowserDock::refreshIcons()
{
    for (auto it = mNodes.constBegin(); it != mNodes.constEnd(); ++it)
        applyIcon(it.key());
}

QTreeWidgetItem *BrowserDock::topLevelItem(NodeKind kind) const
{
    for (int i = 0; i < mTree->topLevelItemCount(); ++i) {
        QTreeWidgetItem *item = mTree->topLevelItem(i);
        if (mNodes.value(item).kind == kind)
            return item;
    }
    return nullptr;
}

void BrowserDock::buildTree()
{
    mTree->clear();
    mNodes.clear();
    clearPending();

    const QList<QStorageInfo> volumes = QStorageInfo::mountedVolumes();
    QStringList driveRoots;
    for (const QStorageInfo &volume : volumes) {
        if (!volume.isValid() || !volume.isReady())
            continue;
        const QString root = QDir::cleanPath(volume.rootPath());
        if (root.isEmpty() || driveRoots.contains(root, Qt::CaseInsensitive))
            continue;
        driveRoots.append(root);
    }
    if (driveRoots.isEmpty()) {
        for (const QFileInfo &drive : QDir::drives()) {
            const QString root = QDir::cleanPath(drive.absoluteFilePath());
            if (!driveRoots.contains(root, Qt::CaseInsensitive))
                driveRoots.append(root);
        }
    }
    std::sort(driveRoots.begin(), driveRoots.end(),
              [](const QString &lhs, const QString &rhs) {
                  return lhs.compare(rhs, Qt::CaseInsensitive) < 0;
              });

    for (const QString &root : std::as_const(driveRoots)) {
        QString label = QDir::toNativeSeparators(root);
        for (const QStorageInfo &volume : volumes) {
            if (!volume.isValid() || !volume.isReady())
                continue;
            if (QDir::cleanPath(volume.rootPath()).compare(root, Qt::CaseInsensitive) != 0)
                continue;
            const QString name = volume.displayName().trimmed();
            if (!name.isEmpty() && name.compare(root, Qt::CaseInsensitive) != 0
                && name.compare(QDir::toNativeSeparators(root), Qt::CaseInsensitive) != 0) {
                label = QStringLiteral("%1 (%2)").arg(label, name);
            }
            break;
        }
        NodeData data;
        data.kind = NodeKind::Drive;
        data.path = root;
        QTreeWidgetItem *drive =
            makeItem(nullptr, label, QStringLiteral("browser-drive"), NodeKind::Drive, data);
        addPlaceholder(drive);
    }

    NodeData postgresData;
    postgresData.kind = NodeKind::PostgresRoot;
    makeItem(nullptr, tr("PostgreSQL"), QStringLiteral("browser-postgres"),
             NodeKind::PostgresRoot, postgresData);

    NodeData sqliteData;
    sqliteData.kind = NodeKind::SqliteFile;
    sqliteData.providerKey = QStringLiteral("sqlite");
    makeItem(nullptr, tr("SQLite"), QStringLiteral("browser-sqlite"),
             NodeKind::SqliteFile, sqliteData);

    populatePostgresRoot();
    populateSqliteRoot();
}

void BrowserDock::populatePostgresRoot()
{
    QTreeWidgetItem *root = topLevelItem(NodeKind::PostgresRoot);
    if (!root)
        return;
    clearChildren(root);
    for (const PostgresConnectionProfile &profile : mSettings.postgresProfiles()) {
        NodeData data;
        data.kind = NodeKind::PostgresConnection;
        data.providerKey = QStringLiteral("postgresql");
        data.connectionId = profile.id;
        QTreeWidgetItem *item =
            makeItem(root, profile.name, QStringLiteral("browser-postgres"),
                     NodeKind::PostgresConnection, data);
        item->setToolTip(0, endpointText(profile));
        addPlaceholder(item);
    }
}

void BrowserDock::populateSqliteRoot()
{
    QTreeWidgetItem *root = topLevelItem(NodeKind::SqliteFile);
    if (!root || !mNodes.value(root).path.isEmpty())
        return;
    clearChildren(root);

    for (const QString &path : mSettings.recentSqlitePaths()) {
        const QFileInfo info(path);
        const bool missing = !info.exists() || !info.isFile();
        NodeData data;
        data.kind = NodeKind::SqliteFile;
        data.providerKey = QStringLiteral("sqlite");
        data.path = path;
        data.loaded = missing;
        data.missing = missing;
        QTreeWidgetItem *item = makeItem(
            root, missing ? tr("%1（文件不存在）").arg(path) : path,
            missing ? QStringLiteral("browser-error") : QStringLiteral("browser-sqlite"),
            NodeKind::SqliteFile, data);
        item->setToolTip(0, path);
        if (!missing)
            addPlaceholder(item);
    }
}

void BrowserDock::onItemExpanded(QTreeWidgetItem *item)
{
    if (!item || !mNodes.contains(item))
        return;
    const NodeData data = mNodes.value(item);
    switch (data.kind) {
    case NodeKind::Drive:
    case NodeKind::Folder:
        loadFolder(item, data.path);
        break;
    case NodeKind::SqliteFile:
        if (!data.path.isEmpty())
            startSqliteCatalog(item, data.path);
        break;
    case NodeKind::PostgresConnection:
        if (!data.loading && !data.loaded)
            refreshPostgresConnection(item);
        break;
    case NodeKind::Table:
        startTableMetadata(item);
        break;
    default:
        break;
    }
}

void BrowserDock::onItemDoubleClicked(QTreeWidgetItem *item, int column)
{
    if (!item || column != 0)
        return;
    const NodeData data = mNodes.value(item);
    if (data.kind == NodeKind::SqliteFile && !data.path.isEmpty()) {
        const QString path = data.path; // addSqliteDatabase 可能插入节点
        addSqliteDatabase(path);
    }
}

void BrowserDock::loadFolder(QTreeWidgetItem *item, const QString &path)
{
    if (!item || !mNodes.contains(item))
        return;
    NodeData data = mNodes.value(item);
    if (data.loading || data.loaded)
        return;

    data.loading = true;
    mNodes.insert(item, data);
    clearChildren(item);

    const QDir dir(path);
    if (!dir.exists() || !dir.isReadable()) {
        addErrorChild(item, tr("无法读取目录: %1").arg(QDir::toNativeSeparators(path)));
        data = mNodes.value(item);
        data.loading = false;
        data.loaded = true;
        mNodes.insert(item, data);
        return;
    }

    const QFileInfoList entries = dir.entryInfoList(
        QDir::Dirs | QDir::Files | QDir::NoDotAndDotDot, QDir::Name | QDir::IgnoreCase);

    for (const QFileInfo &entry : entries) {
        if (!entry.isDir())
            continue;
        NodeData childData;
        childData.kind = NodeKind::Folder;
        childData.path = entry.absoluteFilePath();
        QTreeWidgetItem *child =
            makeItem(item, entry.fileName(), QStringLiteral("browser-folder"),
                     NodeKind::Folder, childData);
        addPlaceholder(child);
    }
    for (const QFileInfo &entry : entries) {
        if (!entry.isFile() || !isSqliteFile(entry))
            continue;
        NodeData childData;
        childData.kind = NodeKind::SqliteFile;
        childData.providerKey = QStringLiteral("sqlite");
        childData.path = normalizedPath(entry.absoluteFilePath());
        makeItem(item, entry.fileName(), QStringLiteral("browser-sqlite"),
                 NodeKind::SqliteFile, childData);
    }

    data = mNodes.value(item);
    data.loading = false;
    data.loaded = true;
    mNodes.insert(item, data);
}

void BrowserDock::reloadFolder(QTreeWidgetItem *item)
{
    if (!item || !mNodes.contains(item))
        return;
    NodeData data = mNodes.value(item);
    if (data.path.isEmpty())
        return;
    clearChildren(item);
    data.loaded = false;
    data.loading = false;
    mNodes.insert(item, data);
    addPlaceholder(item);
    if (item->isExpanded())
        loadFolder(item, data.path);
}

void BrowserDock::dropPendingFor(QTreeWidgetItem *item)
{
    for (auto it = mPending.begin(); it != mPending.end();) {
        if (it.value() == item) {
            mPendingPasswords.remove(it.key());
            it = mPending.erase(it);
        } else {
            ++it;
        }
    }
}

void BrowserDock::clearPending()
{
    mPending.clear();
    mPendingPasswords.clear();
}

void BrowserDock::startSqliteCatalog(QTreeWidgetItem *item, const QString &path)
{
    if (!item || !mNodes.contains(item) || path.isEmpty())
        return;
    NodeData data = mNodes.value(item);
    if (data.loading || data.loaded)
        return;

    dropPendingFor(item);
    data.loading = true;
    mNodes.insert(item, data);
    clearChildren(item);
    addPlaceholder(item);

    const quint64 requestId = mNextRequestId++;
    mPending.insert(requestId, item);
    SqliteCatalogRequest request;
    request.path = path;
    emit sqliteListRequested(requestId, request);
}

void BrowserDock::reloadSqliteCatalog(QTreeWidgetItem *item)
{
    if (!item || !mNodes.contains(item))
        return;
    NodeData data = mNodes.value(item);
    if (data.loading || data.path.isEmpty())
        return;
    data.loaded = false;
    mNodes.insert(item, data);
    startSqliteCatalog(item, data.path);
}

void BrowserDock::startPostgresCatalog(QTreeWidgetItem *item,
                                       const PostgresConnectionProfile &profile,
                                       const QString &password)
{
    if (!item || !mNodes.contains(item))
        return;
    NodeData data = mNodes.value(item);
    if (data.loading)
        return;

    dropPendingFor(item);
    data.loading = true;
    data.loaded = false;
    data.providerKey = QStringLiteral("postgresql");
    data.connectionId = profile.id;
    mNodes.insert(item, data);
    clearChildren(item);
    addPlaceholder(item);

    const quint64 requestId = mNextRequestId++;
    mPending.insert(requestId, item);
    mPendingPasswords.insert(requestId, password);
    PostgresCatalogRequest request;
    request.host = profile.host;
    request.port = profile.port;
    request.database = profile.database;
    request.userName = profile.userName;
    request.password = password;
    emit postgresListRequested(requestId, request);
}

bool BrowserDock::promptPassword(const PostgresConnectionProfile &profile,
                                 QString *password)
{
    bool ok = false;
    const QString text = QInputDialog::getText(
        this, tr("PostgreSQL 密码"),
        tr("请输入连接“%1”的密码。\n%2@%3:%4/%5")
            .arg(profile.name, profile.userName, profile.host)
            .arg(profile.port)
            .arg(profile.database),
        QLineEdit::Password, QString(), &ok);
    if (!ok)
        return false;
    if (password)
        *password = text;
    return true;
}

void BrowserDock::refreshPostgresConnection(QTreeWidgetItem *item)
{
    if (!item || !mNodes.contains(item))
        return;
    NodeData data = mNodes.value(item);
    if (data.loading)
        return;

    PostgresConnectionProfile profile;
    if (!findProfile(data.connectionId, &profile)) {
        const QString message = tr("连接配置不存在");
        clearChildren(item);
        addErrorChild(item, message);
        data.loaded = true;
        mNodes.insert(item, data);
        emit errorOccurred(message);
        return;
    }

    QString password;
    if (mPasswords.contains(profile.id)) {
        password = mPasswords.value(profile.id);
    } else if (!promptPassword(profile, &password)) {
        clearChildren(item);
        data.loaded = false;
        data.loading = false;
        mNodes.insert(item, data);
        item->setExpanded(false);
        return;
    }
    startPostgresCatalog(item, profile, password);
}

void BrowserDock::onPostgresLayersListed(
    quint64 requestId, const QVector<core::DataProviderLayerInfo> &layers,
    const QString &error)
{
    const auto pending = mPending.find(requestId);
    if (pending == mPending.end())
        return;
    QTreeWidgetItem *item = pending.value();
    mPending.erase(pending);
    const QString password = mPendingPasswords.take(requestId);

    if (!item || !mNodes.contains(item))
        return;
    NodeData data = mNodes.value(item);
    data.loading = false;

    if (!error.isEmpty()) {
        data.loaded = false;
        mNodes.insert(item, data);
        mPasswords.remove(data.connectionId);
        clearChildren(item);
        addErrorChild(item, error);
        emit errorOccurred(error);
        return;
    }

    data.loaded = true;
    mNodes.insert(item, data);
    if (!data.connectionId.isEmpty())
        mPasswords.insert(data.connectionId, password);
    clearChildren(item);
    addLayersUnderConnection(item, layers);
    if (layers.isEmpty())
        addInfoChild(item, tr("没有可浏览的空间表"));
}

void BrowserDock::onSqliteLayersListed(
    quint64 requestId, const QVector<core::DataProviderLayerInfo> &layers,
    const QString &error)
{
    const auto pending = mPending.find(requestId);
    if (pending == mPending.end())
        return;
    QTreeWidgetItem *item = pending.value();
    mPending.erase(pending);

    if (!item || !mNodes.contains(item))
        return;
    NodeData data = mNodes.value(item);
    data.loading = false;
    clearChildren(item);

    if (!error.isEmpty()) {
        data.loaded = false;
        mNodes.insert(item, data);
        addErrorChild(item, error);
        emit errorOccurred(error);
        return;
    }

    data.loaded = true;
    mNodes.insert(item, data);
    if (layers.isEmpty())
        addInfoChild(item, tr("没有可浏览的空间表"));
    else
        addLayersUnderSqlite(item, layers);
}

QString BrowserDock::tableText(const core::DataProviderLayerInfo &layer,
                               const QHash<QString, int> &geometryCounts) const
{
    return geometryCounts.value(layer.name, 1) > 1
        ? QStringLiteral("%1 [%2]").arg(layer.name, layer.geometryColumn)
        : layer.name;
}

void BrowserDock::applyTableTooltip(QTreeWidgetItem *item,
                                    const core::DataProviderLayerInfo &layer)
{
    QStringList lines;
    if (!layer.schema.isEmpty())
        lines.append(tr("schema: %1").arg(layer.schema));
    lines.append(tr("几何列: %1").arg(layer.geometryColumn));
    lines.append(tr("CRS: %1").arg(
        layer.crs.isValid() ? layer.crs.authId() : tr("未知")));
    lines.append(tr("key: %1").arg(
        layer.keyColumn.isEmpty() ? tr("无") : layer.keyColumn));
    if (!layer.issue.isEmpty())
        lines.append(tr("issue: %1").arg(layer.issue));
    item->setToolTip(0, lines.join(QStringLiteral("\n")));
}

void BrowserDock::addLayersUnderConnection(
    QTreeWidgetItem *item, const QVector<core::DataProviderLayerInfo> &layers)
{
    const NodeData parentData = mNodes.value(item);
    QMap<QString, QVector<core::DataProviderLayerInfo>> bySchema;
    for (const core::DataProviderLayerInfo &layer : layers)
        bySchema[layer.schema].append(layer);

    for (auto schemaIt = bySchema.constBegin(); schemaIt != bySchema.constEnd(); ++schemaIt) {
        const QString schemaName = schemaIt.key();
        NodeData schemaData;
        schemaData.kind = NodeKind::Schema;
        schemaData.providerKey = QStringLiteral("postgresql");
        schemaData.connectionId = parentData.connectionId;
        schemaData.schema = schemaName;
        schemaData.loaded = true;
        QTreeWidgetItem *schemaItem = makeItem(
            item, schemaName.isEmpty() ? tr("(无 schema)") : schemaName,
            QStringLiteral("browser-schema"), NodeKind::Schema, schemaData);

        const QVector<core::DataProviderLayerInfo> &schemaLayers = schemaIt.value();
        QHash<QString, int> geometryCounts;
        for (const core::DataProviderLayerInfo &layer : schemaLayers)
            geometryCounts[layer.name] += 1;

        for (const core::DataProviderLayerInfo &layer : schemaLayers) {
            NodeData tableData;
            tableData.kind = NodeKind::Table;
            tableData.providerKey = QStringLiteral("postgresql");
            tableData.connectionId = parentData.connectionId;
            tableData.schema = layer.schema;
            tableData.layer = layer.name;
            tableData.geometryColumn = layer.geometryColumn;
            tableData.keyColumn = layer.keyColumn;
            tableData.layerInfo = layer;
            QTreeWidgetItem *tableItem = makeItem(
                schemaItem, tableText(layer, geometryCounts),
                QStringLiteral("browser-table"), NodeKind::Table, tableData);
            applyTableTooltip(tableItem, layer);
            if (!layer.issue.isEmpty()) {
                addErrorChild(tableItem, layer.issue);
                NodeData loaded = mNodes.value(tableItem);
                loaded.loaded = true;
                mNodes.insert(tableItem, loaded);
            } else {
                addPlaceholder(tableItem);
            }
        }
    }
}

void BrowserDock::addLayersUnderSqlite(
    QTreeWidgetItem *item, const QVector<core::DataProviderLayerInfo> &layers)
{
    const NodeData parentData = mNodes.value(item);
    QHash<QString, int> geometryCounts;
    for (const core::DataProviderLayerInfo &layer : layers)
        geometryCounts[layer.name] += 1;

    for (const core::DataProviderLayerInfo &layer : layers) {
        NodeData tableData;
        tableData.kind = NodeKind::Table;
        tableData.providerKey = QStringLiteral("sqlite");
        tableData.path = parentData.path;
        tableData.schema = layer.schema;
        tableData.layer = layer.name;
        tableData.geometryColumn = layer.geometryColumn;
        tableData.keyColumn = layer.keyColumn;
        tableData.layerInfo = layer;
        QTreeWidgetItem *tableItem = makeItem(
            item, tableText(layer, geometryCounts), QStringLiteral("browser-table"),
            NodeKind::Table, tableData);
        applyTableTooltip(tableItem, layer);
        if (!layer.issue.isEmpty()) {
            addErrorChild(tableItem, layer.issue);
            NodeData loaded = mNodes.value(tableItem);
            loaded.loaded = true;
            mNodes.insert(tableItem, loaded);
        } else {
            addPlaceholder(tableItem);
        }
    }
}

void BrowserDock::startTableMetadata(QTreeWidgetItem *item)
{
    if (!item || !mNodes.contains(item))
        return;
    NodeData data = mNodes.value(item);
    if (data.loading || data.loaded)
        return;

    if (!data.layerInfo.issue.isEmpty()) {
        data.loaded = true;
        mNodes.insert(item, data);
        if (item->childCount() == 0)
            addErrorChild(item, data.layerInfo.issue);
        return;
    }

    TableMetadataRequest request;
    request.providerKey = data.providerKey;
    request.schema = data.schema;
    request.layer = data.layer;
    request.geometryColumn = data.geometryColumn;
    request.keyColumn = data.keyColumn;

    if (isPostgresProviderKey(data.providerKey)) {
        PostgresConnectionProfile profile;
        if (!findProfile(data.connectionId, &profile)) {
            const QString message = tr("连接配置不存在");
            clearChildren(item);
            addErrorChild(item, message);
            data.loaded = true;
            data.loading = false;
            mNodes.insert(item, data);
            emit errorOccurred(message);
            return;
        }
        request.host = profile.host;
        request.port = profile.port;
        request.database = profile.database;
        request.userName = profile.userName;
        request.password = mPasswords.value(data.connectionId);
    } else if (data.providerKey == QLatin1String("sqlite")) {
        request.path = data.path;
    }

    dropPendingFor(item);
    data.loading = true;
    mNodes.insert(item, data);
    clearChildren(item);
    addPlaceholder(item);

    const quint64 requestId = mNextRequestId++;
    mPending.insert(requestId, item);
    emit tableMetadataRequested(requestId, request);
}

void BrowserDock::reloadTableMetadata(QTreeWidgetItem *item)
{
    if (!item || !mNodes.contains(item))
        return;
    NodeData data = mNodes.value(item);
    if (data.loading)
        return;
    data.loaded = false;
    mNodes.insert(item, data);
    startTableMetadata(item);
}

void BrowserDock::onTableMetadataLoaded(
    quint64 requestId, const core::DataProviderLayerInfo &layer,
    const BrowserTableMetadata &metadata)
{
    const auto pending = mPending.find(requestId);
    if (pending == mPending.end())
        return;
    QTreeWidgetItem *item = pending.value();
    mPending.erase(pending);

    if (!item || !mNodes.contains(item))
        return;
    NodeData data = mNodes.value(item);
    data.loading = false;
    data.loaded = true;
    data.layerInfo = layer;
    mNodes.insert(item, data);
    clearChildren(item);
    applyTableTooltip(item, layer);

    if (!metadata.error.isEmpty()) {
        addErrorChild(item, metadata.error);
        emit errorOccurred(metadata.error);
        return;
    }

    const QString typeName = metadata.wkbTypeName.isEmpty()
        ? QStringLiteral("Unknown")
        : metadata.wkbTypeName;
    const QString crsName = metadata.crsAuthId.isEmpty()
        ? tr("未知 CRS")
        : metadata.crsAuthId;

    NodeData fieldData;
    fieldData.kind = NodeKind::Field;
    makeItem(item, tr("geom : %1 (%2)").arg(typeName, crsName),
             QStringLiteral("browser-geometry"), NodeKind::Field, fieldData);

    fieldData = NodeData();
    fieldData.kind = NodeKind::Field;
    makeItem(item, tr("key : %1").arg(
                 layer.keyColumn.isEmpty() ? tr("无") : layer.keyColumn),
             QStringLiteral("browser-key"), NodeKind::Field, fieldData);

    for (const BrowserField &field : metadata.fields) {
        NodeData attributeData;
        attributeData.kind = NodeKind::Field;
        makeItem(item, QStringLiteral("%1 : %2").arg(field.name, field.typeName),
                 QStringLiteral("browser-field"), NodeKind::Field, attributeData);
    }
}

bool BrowserDock::findProfile(const QString &id,
                              PostgresConnectionProfile *profile) const
{
    if (!profile)
        return false;
    for (const PostgresConnectionProfile &candidate : mSettings.postgresProfiles()) {
        if (candidate.id == id) {
            *profile = candidate;
            return true;
        }
    }
    return false;
}

QTreeWidgetItem *BrowserDock::parentConnectionItem(QTreeWidgetItem *item) const
{
    for (QTreeWidgetItem *current = item; current; current = current->parent()) {
        if (mNodes.value(current).kind == NodeKind::PostgresConnection)
            return current;
    }
    return nullptr;
}

void BrowserDock::createPostgresConnection()
{
    PostgresConnectionDialog dialog(mSettings, nullptr, this);
    if (dialog.exec() != QDialog::Accepted)
        return;

    const PostgresConnectionProfile profile = dialog.profile();
    if (!mSettings.savePostgresProfile(profile)) {
        emit errorOccurred(tr("保存连接配置失败：%1").arg(profile.name));
        return;
    }
    emit infoOccurred(tr("已保存 PostgreSQL 连接：%1").arg(profile.name));

    populatePostgresRoot();
    QTreeWidgetItem *root = topLevelItem(NodeKind::PostgresRoot);
    if (!root)
        return;
    root->setExpanded(true);
    for (int i = 0; i < root->childCount(); ++i) {
        QTreeWidgetItem *item = root->child(i);
        if (mNodes.value(item).connectionId != profile.id)
            continue;
        startPostgresCatalog(item, profile, dialog.password());
        item->setExpanded(true);
        mTree->setCurrentItem(item);
        break;
    }
}

void BrowserDock::editPostgresConnection(QTreeWidgetItem *item)
{
    if (!item || !mNodes.contains(item))
        return;
    NodeData data = mNodes.value(item);
    PostgresConnectionProfile existing;
    if (!findProfile(data.connectionId, &existing)) {
        emit errorOccurred(tr("连接配置不存在"));
        return;
    }

    PostgresConnectionDialog dialog(mSettings, &existing, this);
    if (dialog.exec() != QDialog::Accepted)
        return;

    const PostgresConnectionProfile updated = dialog.profile();
    const bool endpointChanged = updated.host != existing.host
        || updated.port != existing.port
        || updated.database != existing.database
        || updated.userName != existing.userName;
    if (!mSettings.savePostgresProfile(updated)) {
        emit errorOccurred(tr("保存连接配置失败：%1").arg(updated.name));
        return;
    }

    if (endpointChanged)
        mPasswords.remove(existing.id);
    if (!dialog.password().isEmpty())
        mPasswords.insert(existing.id, dialog.password());
    emit infoOccurred(tr("已更新 PostgreSQL 连接：%1").arg(updated.name));
    populatePostgresRoot();
}

void BrowserDock::removePostgresConnection(QTreeWidgetItem *item)
{
    if (!item || !mNodes.contains(item))
        return;
    const NodeData data = mNodes.value(item);
    PostgresConnectionProfile profile;
    const QString label = findProfile(data.connectionId, &profile)
        ? profile.name
        : data.connectionId;
    const QMessageBox::StandardButton answer = QMessageBox::question(
        this, tr("移除连接"),
        tr("确定移除连接“%1”吗？\n只会删除保存的连接配置，不会删除数据库。").arg(label),
        QMessageBox::Yes | QMessageBox::No, QMessageBox::No);
    if (answer != QMessageBox::Yes)
        return;

    if (!mSettings.removePostgresProfile(data.connectionId)) {
        emit errorOccurred(tr("移除连接配置失败：%1").arg(label));
        return;
    }
    mPasswords.remove(data.connectionId);
    emit infoOccurred(tr("已移除 PostgreSQL 连接：%1（数据库未被删除）").arg(label));
    populatePostgresRoot();
}

void BrowserDock::addSqliteWithDialog()
{
    const QString path = QFileDialog::getOpenFileName(
        this, tr("添加 SQLite 数据库"), QString(),
        tr("SQLite 数据库 (*.sqlite *.sqlite3 *.db);;所有文件 (*)"));
    if (!path.isEmpty())
        addSqliteDatabase(path);
}

void BrowserDock::removeSqliteEntry(QTreeWidgetItem *item)
{
    if (!item || !mNodes.contains(item))
        return;
    const NodeData data = mNodes.value(item);
    if (data.path.isEmpty())
        return;
    mSettings.removeRecentSqlitePath(data.path);
    populateSqliteRoot();
}

void BrowserDock::addSqliteDatabase(const QString &path)
{
    if (path.trimmed().isEmpty())
        return;
    const QFileInfo info(QDir::fromNativeSeparators(path));
    if (!info.exists() || !info.isFile()) {
        emit errorOccurred(tr("文件不存在: %1").arg(QDir::toNativeSeparators(path)));
        return;
    }

    const QString absolute = normalizedPath(path);
    mSettings.addRecentSqlitePath(absolute);

    QTreeWidgetItem *root = topLevelItem(NodeKind::SqliteFile);
    if (!root || !mNodes.value(root).path.isEmpty())
        return;

    QTreeWidgetItem *existing = nullptr;
    for (int i = 0; i < root->childCount(); ++i) {
        QTreeWidgetItem *child = root->child(i);
        if (mNodes.value(child).path.compare(absolute, Qt::CaseInsensitive) == 0) {
            existing = child;
            break;
        }
    }

    if (existing) {
        const int index = root->indexOfChild(existing);
        if (index > 0) {
            QTreeWidgetItem *taken = root->takeChild(index);
            root->insertChild(0, taken);
        }

        NodeData data = mNodes.value(existing);
        if (data.missing) {
            clearChildren(existing);
            NodeData refreshed;
            refreshed.kind = NodeKind::SqliteFile;
            refreshed.iconKey = QStringLiteral("browser-sqlite");
            refreshed.providerKey = QStringLiteral("sqlite");
            refreshed.path = absolute;
            data = refreshed;
            mNodes.insert(existing, data);
            existing->setText(0, absolute);
            applyIcon(existing);
        }

        root->setExpanded(true);
        existing->setExpanded(true);
        const NodeData current = mNodes.value(existing);
        if (!current.loaded && !current.loading)
            startSqliteCatalog(existing, absolute);
        mTree->setCurrentItem(existing);
        return;
    }

    NodeData data;
    data.kind = NodeKind::SqliteFile;
    data.providerKey = QStringLiteral("sqlite");
    data.path = absolute;
    QTreeWidgetItem *item = makeItem(root, absolute, QStringLiteral("browser-sqlite"),
                                     NodeKind::SqliteFile, data);
    item->setToolTip(0, absolute);
    const int appendedIndex = root->indexOfChild(item);
    if (appendedIndex > 0) {
        QTreeWidgetItem *taken = root->takeChild(appendedIndex);
        root->insertChild(0, taken);
    }
    root->setExpanded(true);
    item->setExpanded(true);
    // 不依赖 setExpanded() 是否同步触发 itemExpanded：显式启动目录查询。
    // 若信号已先触发，startSqliteCatalog() 的 loading 守卫会忽略第二次调用。
    startSqliteCatalog(item, absolute);
    mTree->setCurrentItem(item);
}

void BrowserDock::showContextMenu(const QPoint &position)
{
    QTreeWidgetItem *item = mTree->itemAt(position);
    if (!item)
        return;
    mTree->setCurrentItem(item);
    const NodeData data = mNodes.value(item);
    QMenu menu(this);
    const QPoint global = mTree->viewport()->mapToGlobal(position);

    switch (data.kind) {
    case NodeKind::Drive:
    case NodeKind::Folder: {
        QAction *refresh = menu.addAction(tr("刷新"));
        if (menu.exec(global) == refresh)
            reloadFolder(item);
        break;
    }
    case NodeKind::PostgresRoot: {
        QAction *create = menu.addAction(tr("新建连接…"));
        QAction *refresh = menu.addAction(tr("刷新"));
        QAction *selected = menu.exec(global);
        if (selected == create)
            createPostgresConnection();
        else if (selected == refresh)
            populatePostgresRoot();
        break;
    }
    case NodeKind::PostgresConnection: {
        QAction *refresh = menu.addAction(tr("刷新"));
        QAction *edit = menu.addAction(tr("编辑连接…"));
        menu.addSeparator();
        QAction *remove = menu.addAction(tr("移除连接"));
        QAction *selected = menu.exec(global);
        if (selected == refresh)
            refreshPostgresConnection(item);
        else if (selected == edit)
            editPostgresConnection(item);
        else if (selected == remove)
            removePostgresConnection(item);
        break;
    }
    case NodeKind::Schema: {
        QAction *refresh = menu.addAction(tr("刷新"));
        if (menu.exec(global) == refresh) {
            QTreeWidgetItem *connection = parentConnectionItem(item);
            if (connection)
                refreshPostgresConnection(connection);
        }
        break;
    }
    case NodeKind::Table: {
        QAction *refresh = menu.addAction(tr("刷新"));
        if (menu.exec(global) == refresh)
            reloadTableMetadata(item);
        break;
    }
    case NodeKind::SqliteFile: {
        if (data.path.isEmpty()) {
            QAction *add = menu.addAction(tr("添加数据库…"));
            QAction *refresh = menu.addAction(tr("刷新"));
            QAction *selected = menu.exec(global);
            if (selected == add)
                addSqliteWithDialog();
            else if (selected == refresh)
                populateSqliteRoot();
        } else {
            QAction *refresh = menu.addAction(tr("刷新"));
            QAction *remove = nullptr;
            QTreeWidgetItem *parent = item->parent();
            // 只有 SQLite 根源列表中的条目才提供“从列表移除”；
            // 目录树里发现的数据库文件只刷新，避免误导为删除文件。
            if (parent && mNodes.value(parent).kind == NodeKind::SqliteFile
                && mNodes.value(parent).path.isEmpty()) {
                menu.addSeparator();
                remove = menu.addAction(tr("从列表移除"));
            }
            QAction *selected = menu.exec(global);
            if (selected == refresh)
                reloadSqliteCatalog(item);
            else if (remove && selected == remove)
                removeSqliteEntry(item);
        }
        break;
    }
    default:
        break;
    }
}

} // namespace app
```

- [ ] **Step 5: 运行测试，确认通过**

Run: `scripts\build.bat debug`

Run: `ctest --preset ninja-debug -R tst_browser --output-on-failure`

Expected: PASS（对话框与 BrowserDock 用例）。

- [ ] **Step 6: 提交**

```bash
git add src/app/ui/docks/browserdock.h src/app/ui/docks/browserdock.cpp tests/tst_browser.cpp tests/CMakeLists.txt
git commit -m "feat(app): 增加 Browser 面板"
```

---

## Task 8: MainWindow 集成、图标与文档

**Files:**
- Modify: `src/app/ui/icons.cpp`
- Modify: `src/app/ui/mainwindow.h`
- Modify: `src/app/ui/mainwindow.cpp`
- Modify: `src/app/CMakeLists.txt`
- Modify: `docs/design/core-library-design.md`
- Test: `tests/tst_browser.cpp`（已存在）

**Interfaces:**
- Consumes: Task 7 的 `BrowserDock`、`addSqliteDatabase`、`errorOccurred`、`infoOccurred`；Task 4–6 的全部 app 源文件。
- Produces: 默认布局中 Browser 在 Layers 上方、面板菜单入口、布局版本 2、事件日志接线、10 个 Browser 图标。

- [ ] **Step 1: 添加图标**

在 `src/app/ui/icons.cpp` 的 `keyboard` 分支之后、`// ---- 计划功能通用图标 ----` 之前插入：

```cpp
    // ---- Browser ----
    else if (key == QLatin1String("browser-drive")) {
        p.drawRoundedRect(QRectF(2.5, 6, 19, 12), 2, 2);
        p.drawLine(QPointF(2.5, 9.5), QPointF(21.5, 9.5));
        p.setBrush(color);
        p.drawEllipse(QPointF(18.5, 14.5), 1.0, 1.0);
        p.setBrush(Qt::NoBrush);
    } else if (key == QLatin1String("browser-folder")) {
        QPainterPath folder;
        folder.moveTo(3, 7);
        folder.lineTo(9, 7);
        folder.lineTo(11, 9.5);
        folder.lineTo(21, 9.5);
        folder.lineTo(21, 19);
        folder.lineTo(3, 19);
        folder.closeSubpath();
        p.drawPath(folder);
    } else if (key == QLatin1String("browser-sqlite")) {
        p.drawEllipse(QRectF(4.5, 3.5, 15, 4.5));
        p.drawLine(QPointF(4.5, 5.75), QPointF(4.5, 18.25));
        p.drawLine(QPointF(19.5, 5.75), QPointF(19.5, 18.25));
        p.drawArc(QRectF(4.5, 16, 15, 4.5), 180 * 16, 180 * 16);
        p.drawArc(QRectF(4.5, 11, 15, 4.5), 180 * 16, 180 * 16);
    } else if (key == QLatin1String("browser-postgres")) {
        p.drawRoundedRect(QRectF(4, 3.5, 16, 5), 1.5, 1.5);
        p.drawRoundedRect(QRectF(4, 9.5, 16, 5), 1.5, 1.5);
        p.drawRoundedRect(QRectF(4, 15.5, 16, 5), 1.5, 1.5);
        p.setBrush(color);
        p.drawEllipse(QPointF(7, 6), 0.9, 0.9);
        p.drawEllipse(QPointF(7, 12), 0.9, 0.9);
        p.drawEllipse(QPointF(7, 18), 0.9, 0.9);
        p.setBrush(Qt::NoBrush);
    } else if (key == QLatin1String("browser-schema")) {
        p.drawRoundedRect(QRectF(3, 4, 18, 16), 2, 2);
        p.drawLine(QPointF(3, 8), QPointF(21, 8));
        p.drawLine(QPointF(8, 8), QPointF(8, 20));
        p.drawLine(QPointF(13, 11), QPointF(18, 11));
        p.drawLine(QPointF(13, 14.5), QPointF(18, 14.5));
        p.drawLine(QPointF(13, 18), QPointF(18, 18));
    } else if (key == QLatin1String("browser-table")) {
        p.drawRect(QRectF(3, 4, 18, 16));
        p.drawLine(QPointF(3, 9), QPointF(21, 9));
        p.drawLine(QPointF(3, 14.5), QPointF(21, 14.5));
        p.drawLine(QPointF(9, 4), QPointF(9, 20));
        p.drawLine(QPointF(15, 4), QPointF(15, 20));
    } else if (key == QLatin1String("browser-field")) {
        QPainterPath tag;
        tag.moveTo(3, 5);
        tag.lineTo(14, 5);
        tag.lineTo(21, 12);
        tag.lineTo(14, 19);
        tag.lineTo(3, 19);
        tag.closeSubpath();
        p.drawPath(tag);
        p.setBrush(color);
        p.drawEllipse(QPointF(7, 12), 1.4, 1.4);
        p.setBrush(Qt::NoBrush);
    } else if (key == QLatin1String("browser-geometry")) {
        QPainterPath polygon;
        polygon.moveTo(4, 17);
        polygon.lineTo(7, 6);
        polygon.lineTo(15, 4);
        polygon.lineTo(20, 12);
        polygon.lineTo(13, 20);
        polygon.closeSubpath();
        p.drawPath(polygon);
        p.setBrush(color);
        p.drawEllipse(QPointF(7, 6), 1.2, 1.2);
        p.drawEllipse(QPointF(15, 4), 1.2, 1.2);
        p.drawEllipse(QPointF(20, 12), 1.2, 1.2);
        p.drawEllipse(QPointF(13, 20), 1.2, 1.2);
        p.setBrush(Qt::NoBrush);
    } else if (key == QLatin1String("browser-key")) {
        p.drawEllipse(QPointF(8, 8), 4, 4);
        p.drawLine(QPointF(10.8, 10.8), QPointF(20, 20));
        p.drawLine(QPointF(17, 17), QPointF(19.5, 14.5));
        p.drawLine(QPointF(14, 14), QPointF(16.5, 11.5));
    } else if (key == QLatin1String("browser-error")) {
        QPainterPath triangle;
        triangle.moveTo(12, 2.5);
        triangle.lineTo(22, 20.5);
        triangle.lineTo(2, 20.5);
        triangle.closeSubpath();
        p.drawPath(triangle);
        p.drawLine(QPointF(12, 8), QPointF(12, 14));
        p.setBrush(color);
        p.drawEllipse(QPointF(12, 17.5), 1.1, 1.1);
        p.setBrush(Qt::NoBrush);
    }
```

- [ ] **Step 2: 加入 app 构建源文件**

在 `src/app/CMakeLists.txt` 的 `# ---- 界面外壳 ----` 之前加入：

```cmake
    # ---- Browser ----
    browser/browsersettings.cpp
    browser/browsersettings.h
    browser/browserworker.cpp
    browser/browserworker.h
```

在停靠面板列表中加入：

```cmake
    ui/docks/browserdock.cpp
    ui/docks/browserdock.h
```

在界面外壳列表中加入：

```cmake
    ui/dialogs/postgresconnectiondialog.cpp
    ui/dialogs/postgresconnectiondialog.h
```

- [ ] **Step 3: 接入 MainWindow**

修改 `src/app/ui/mainwindow.h`：

1. 在前置声明中加入 `class BrowserDock;`。
2. 在 `LayersDock *m_layersDock = nullptr;` 前加入：

```cpp
    BrowserDock *m_browserDock = nullptr;
```

修改 `src/app/ui/mainwindow.cpp`：

1. include 区加入 `#include "ui/docks/browserdock.h"`。
2. 将 `constexpr int kLayoutStateVersion = 1;` 改为 `constexpr int kLayoutStateVersion = 2;`。
3. 将 `dockOrder` 的第一个元素前加入 `QStringLiteral("BrowserDock"),`。
4. 将 `buildDocks()` 中的左侧代码替换为：

```cpp
    // ---- 左侧：Browser 在上，Layers 在下 ----
    m_browserDock = new BrowserDock(this);
    addDockWidget(Qt::LeftDockWidgetArea, m_browserDock);
    m_layersDock = new LayersDock(m_ctrl, this);
    // 最小宽度是停靠面板宽度的「地板」：只靠 resizeDocks() 定宽并不可靠，
    // 窗口尺寸分配之后会被重新压缩，图层名会被省略成「节…」甚至全空。
    m_layersDock->setMinimumWidth(200);
    addDockWidget(Qt::LeftDockWidgetArea, m_layersDock);
    splitDockWidget(m_browserDock, m_layersDock, Qt::Vertical);
```

5. 在 `m_docks` 的初始化列表最前面加入：

```cpp
                               static_cast<QDockWidget *>(m_browserDock),
```

6. 在 `buildDocks()` 的面板信号连接区加入：

```cpp
    connect(m_browserDock, &BrowserDock::errorOccurred, this, [this](const QString &message) {
        addEvent(message, EventKind::Error);
        setStatusText(message, QStringLiteral("red"));
    });
    connect(m_browserDock, &BrowserDock::infoOccurred, this, [this](const QString &message) {
        addEvent(message, EventKind::Info);
        setStatusText(message, QString());
    });
```

7. 在 `resetLayout()` 的 `docks` 列表最前加入 `m_browserDock,`，并替换左侧重排：

```cpp
    addDockWidget(Qt::LeftDockWidgetArea, m_browserDock);
    addDockWidget(Qt::LeftDockWidgetArea, m_layersDock);
    splitDockWidget(m_browserDock, m_layersDock, Qt::Vertical);
```

8. 将 `applyDefaultDockSizes()` 的第一行替换为：

```cpp
    resizeDocks({ m_browserDock, m_layersDock }, { 268, 268 }, Qt::Horizontal);
```

- [ ] **Step 4: 更新核心库文档**

修改 `docs/design/core-library-design.md`：

1. 目录结构中的 provider 行改为：

```text
│   └── provider/     DataProvider / DataProviderCatalog / FeatureIterator /
│                     DataProviderRegistry / DataSourceURI +
│                     内存 / SQLite / PostgreSQL 实现（已实现）
```

2. 第 7 节表格后补一段：

```markdown
Provider 层（`DataProvider` / `DataProviderRegistry` / `DataSourceURI` / 内存 /
SQLite / PostgreSQL）与只读目录发现接口 `DataProviderCatalog` 已落地；Catalog
只枚举空间表与元数据，不统计要素数，GUI 不执行数据库方言 SQL。
```

3. 第 8 节的测试数量改为：

```markdown
- 当前：启用 SQLite/GEOS 时 27 个测试目标，全部通过；未启用 SQLite 时为 24 个
  （少 `tst_sqlitecatalog` / `tst_browserworker` / `tst_sqliteprovider` 三个目标）；
  若 GEOS 也未启用，再少 `tst_geometry`。
```

4. 第 9 节进度补一句：

```markdown
- Browser（磁盘目录 / PostgreSQL / SQLite 浏览、连接管理）已接入 app。
```

- [ ] **Step 5: 构建并运行完整测试**

Run: `scripts\build.bat debug`

Run: `scripts\test.bat`

Expected: 全部测试 PASS。设置 `OSM_TEST_PG_URI` 时 `tst_postgrescatalog`/`tst_postgresprovider` 的集成用例执行；未设置时 QSKIP。找不到 SpatiaLite 时 SQLite 集成用例 QSKIP。

- [ ] **Step 6: 手工验收（按规格 9.3）**

启动应用：`scripts\run.bat`（或构建目录中的 `osm_workbench.exe`）。逐项确认：

1. 默认布局左侧 Browser 在上、Layers 在下；两个面板都可拖动、浮动、关闭，面板菜单含“浏览器”。
2. Browser 树默认显示盘符、PostgreSQL、SQLite；展开盘符/目录只显示子目录和 `.sqlite/.sqlite3/.db` 文件；目录读取失败显示错误子节点且不弹窗。
3. SQLite 根右键“添加数据库…”后，文件进入最近列表；双击 SQLite 文件也能加入；重启后列表保留，最多 20 条；右键“从列表移除”后文件仍存在。
4. PostgreSQL 根右键“新建连接…”创建连接；首次展开弹出密码输入框；密码错误后节点显示错误并清空缓存；再次展开重新询问。
5. 编辑连接改变主机/端口/数据库/用户名后，再次展开重新询问密码；只改名称不重新询问。
6. 移除连接只删除配置，不删除数据库；确认框明确说明这一点。
7. PostgreSQL schema/表/字段节点文本与规格 6.3 一致；缺少整数主键的表显示 `issue`，不发起 Provider 元数据请求。
8. 切换浅色/深色主题后 Browser 图标颜色跟随；关闭再打开 Browser 面板不丢配置。
9. 旧版本布局配置（版本 1）升级后 Browser 可见；“重置布局”后 Browser 仍在 Layers 上方且默认宽度接近 268。

- [ ] **Step 7: 提交**

```bash
git add src/app/ui/icons.cpp src/app/ui/mainwindow.h src/app/ui/mainwindow.cpp src/app/CMakeLists.txt docs/design/core-library-design.md
git commit -m "feat(app): 将 Browser 接入主窗口"
```

---

## Self-Review 记录

- 规格 5.1–5.6（Catalog 类型、注册表、PostgreSQL/SQLite 目录、URI 规则）→ Task 1–3。
- 规格 6.1（BrowserDock API、objectName、停靠区域、默认布局、重置、版本号）→ Task 7–8。
- 规格 6.2（树结构、盘符/目录懒加载、SQLite 最近列表、PG 连接折叠、schema/table/field 文本与 tooltip）→ Task 7。
- 规格 6.3（右键菜单与刷新/移除语义）→ Task 7。
- 规格 6.4（对话框字段、校验、自动命名、UUID、objectName）→ Task 6。
- 规格 6.5（密码会话缓存、首次提示、失败清除、编辑端点清除、不持久化）→ Task 6–7。
- 规格 6.6（异步请求/结果类型、worker 生命周期、pending 映射）→ Task 5、7。
- 规格 7（BrowserSettings INI 注入、无效项容错、最近路径限制、无密码键）→ Task 4。
- 规格 8（10 个图标）→ Task 8。
- 规格 9（测试目标与手动验收）→ Task 1–8。
- 规格 10（验收：测试、无机器路径/密码、只读、默认布局升级）→ Global Constraints + Task 8 手工验收。
- 类型一致性：`DataProviderLayerInfo`、`BrowserSettings`、`BrowserWorker` 请求/结果类型、`BrowserDock` 方法在各任务中名称一致；`openPostgresDatabase`/`openSqliteDatabase`/`loadSpatialiteExtension` 仅作为同一翻译单元内的共享助手。
- 规格 9.2 的“复用 SQLite harness”已落地：Task 3 把 `tst_sqliteprovider.cpp`
  的三个匿名助手替换为 `tests/support/spatialitefixture.h`，不保留第二套加载逻辑。
- 复查修正：`readSqliteColumns()` 检查 `sqlite3_step()` 的终止码并处理 NULL 文本；
  `addSqliteDatabase()` 新建节点后显式调用 `startSqliteCatalog()`，不再依赖
  `setExpanded(true)` 是否同步发出 `itemExpanded`。
