// ============================================================================
// tst_providerregistry.cpp —— DataProviderRegistry 单元测试
// 覆盖：内置 key、大小写不敏感、按 URI 创建、未知 scheme、空表的自定义
//       注册与注销、覆盖内置工厂、非法注册。
// ============================================================================

#include "io/provider/DataProviderRegistry.h"
#include "io/provider/MemoryDataProvider.h"
#include "io/provider/DataProviderCatalog.h"

#include <utility>

#include <QtTest>

using namespace core;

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

class TestProviderRegistry : public QObject
{
    Q_OBJECT

private slots:
    void builtins();
    void createByUri();
    void unknownScheme();
    void invalidUri();
    void registerAndUnregister();
    void rejectInvalidRegistration();
    void overrideBuiltin();
    void catalogRegisterAndCreate();
    void catalogUnknownScheme();
    void catalogRejectInvalidRegistration();
    void catalogBuiltinsIncludePostgres();
};

void TestProviderRegistry::builtins()
{
    DataProviderRegistry &registry = DataProviderRegistry::instance();
    QVERIFY(registry.contains(QStringLiteral("memory")));
    QVERIFY(registry.contains(QStringLiteral("MEMORY")));
    QVERIFY(registry.providerKeys().contains(QStringLiteral("memory")));
    QVERIFY(!registry.contains(QStringLiteral("no-such-provider")));
    QVERIFY(!DataProviderRegistry().contains(QStringLiteral("memory")));   // 空表
}

void TestProviderRegistry::createByUri()
{
    QString error;
    auto provider = DataProviderRegistry::instance().createProvider(
        QStringLiteral("memory:?crs=EPSG%3A4326&field=name:String"), &error);
    QVERIFY2(provider, qPrintable(error));
    QVERIFY(error.isEmpty());
    QCOMPARE(provider->name(), QStringLiteral("memory"));
    QCOMPARE(provider->fields().count(), 1);
    QCOMPARE(provider->crs().authId(), QStringLiteral("EPSG:4326"));
}

void TestProviderRegistry::unknownScheme()
{
    QString error;
    auto provider = DataProviderRegistry::instance().createProvider(
        QStringLiteral("oracle:?layer=x"), &error);
    QVERIFY(!provider);
    QVERIFY(error.contains(QStringLiteral("oracle")));
}

void TestProviderRegistry::invalidUri()
{
    QString error;
    QVERIFY(!DataProviderRegistry::instance().createProvider(QString(), &error));
    QVERIFY(!error.isEmpty());
}

void TestProviderRegistry::registerAndUnregister()
{
    DataProviderRegistry registry;   // 局部空表，不污染全局实例
    QVERIFY(registry.registerProvider(
        QStringLiteral("Test-Custom"),
        [](const DataSourceURI &, QString *error) -> std::unique_ptr<DataProvider> {
            if (error)
                error->clear();
            Fields fields;
            fields.append(Field(QStringLiteral("id"), FieldType::Int64));
            return std::make_unique<MemoryDataProvider>(fields);
        }));
    QVERIFY(registry.contains(QStringLiteral("test-custom")));

    QString error;
    auto provider = registry.createProvider(QStringLiteral("test-custom:?x=1"), &error);
    QVERIFY2(provider, qPrintable(error));
    QCOMPARE(provider->fields().count(), 1);

    QVERIFY(registry.unregisterProvider(QStringLiteral("TEST-CUSTOM")));
    QVERIFY(!registry.contains(QStringLiteral("test-custom")));
    QVERIFY(!registry.unregisterProvider(QStringLiteral("test-custom")));

    // 工厂返回 nullptr 且未写原因时，注册表补一条通用错误
    QVERIFY(registry.registerProvider(
        QStringLiteral("test-null"),
        [](const DataSourceURI &, QString *) -> std::unique_ptr<DataProvider> {
            return nullptr;
        }));
    error.clear();
    QVERIFY(!registry.createProvider(QStringLiteral("test-null:?a=b"), &error));
    QVERIFY(!error.isEmpty());
}

void TestProviderRegistry::rejectInvalidRegistration()
{
    DataProviderRegistry registry;
    QVERIFY(!registry.registerProvider(QString(), {}));
    QVERIFY(!registry.registerProvider(
        QStringLiteral("  "), [](const DataSourceURI &, QString *) {
            return std::unique_ptr<DataProvider>();
        }));
    QVERIFY(!registry.registerProvider(QStringLiteral("test-empty"),
                                       DataProviderRegistry::Factory()));
}

void TestProviderRegistry::overrideBuiltin()
{
    DataProviderRegistry registry;
    QVERIFY(registry.registerProvider(
        QStringLiteral("memory"),
        [](const DataSourceURI &, QString *error) -> std::unique_ptr<DataProvider> {
            if (error)
                error->clear();
            Fields fields;
            fields.append(Field(QStringLiteral("override"), FieldType::Bool));
            return std::make_unique<MemoryDataProvider>(fields);
        }));
    auto provider = registry.createProvider(QStringLiteral("memory:"));
    QVERIFY(provider);
    QCOMPARE(provider->fields().count(), 1);
    QCOMPARE(provider->fields().at(0).name(), QStringLiteral("override"));

    // 全局实例不受局部注册表影响
    auto global = DataProviderRegistry::instance().createProvider(
        QStringLiteral("memory:?field=name:String"));
    QVERIFY(global);
    QCOMPARE(global->fields().at(0).name(), QStringLiteral("name"));
}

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

void TestProviderRegistry::catalogBuiltinsIncludePostgres()
{
    const DataProviderRegistry &registry = DataProviderRegistry::instance();
    const QStringList keys = registry.catalogProviderKeys();
    QVERIFY(keys.contains(QStringLiteral("postgresql")));
    QVERIFY(keys.contains(QStringLiteral("postgres")));
#ifdef OSM_WB_HAVE_SQLITE
    QVERIFY(keys.contains(QStringLiteral("sqlite")));
#else
    QVERIFY(!keys.contains(QStringLiteral("sqlite")));
#endif
    QVERIFY(!keys.contains(QStringLiteral("memory")));

    QString error;
    QVERIFY(!registry.createCatalog(
        DataSourceURI(QStringLiteral("postgresql://alice:topsecret@localhost:5432/")), &error));
    QVERIFY(!error.isEmpty());
    QVERIFY(!error.contains(QStringLiteral("topsecret")));
}

QTEST_MAIN(TestProviderRegistry)
#include "tst_providerregistry.moc"
