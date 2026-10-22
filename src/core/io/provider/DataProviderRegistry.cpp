// ============================================================================
// core/io/provider/DataProviderRegistry.cpp —— 注册表实现
// 说明见 DataProviderRegistry.h。全局实例用函数内静态对象惰性初始化，
// 避免静态初始化顺序问题；实例本身不加锁（见头文件的线程约定）。
// ============================================================================

#include "io/provider/DataProviderRegistry.h"

#include "io/provider/DataProviderCatalog.h"
#include "io/provider/MemoryDataProvider.h"
#include "io/provider/PostgresDataProvider.h"

#ifdef OSM_WB_HAVE_SQLITE
#include "io/provider/SqliteDataProvider.h"
#endif

namespace core {

namespace {

QString normalizedKey(const QString &key)
{
    return key.trimmed().toLower();
}

} // namespace

DataProviderRegistry &DataProviderRegistry::instance()
{
    static DataProviderRegistry registry = [] {
        DataProviderRegistry builtins;
        builtins.registerBuiltinProviders();   // 先填充，再整体返回
        return builtins;
    }();
    return registry;
}

void DataProviderRegistry::registerBuiltinProviders()
{
    registerProvider(QStringLiteral("memory"),
                     [](const DataSourceURI &uri, QString *error) {
                         return MemoryDataProvider::fromUri(uri, error);
                     });

    auto postgresFactory = [](const DataSourceURI &uri, QString *error) {
        return PostgresDataProvider::fromUri(uri, error);
    };
    registerProvider(QStringLiteral("postgresql"), postgresFactory);
    registerProvider(QStringLiteral("postgres"), postgresFactory);   // 别名

    auto postgresCatalogFactory = [](const DataSourceURI &uri, QString *error)
        -> std::unique_ptr<DataProviderCatalog> {
        return PostgresDataProvider::createCatalog(uri, error);
    };
    registerCatalogProvider(QStringLiteral("postgresql"), postgresCatalogFactory);
    registerCatalogProvider(QStringLiteral("postgres"), postgresCatalogFactory);

#ifdef OSM_WB_HAVE_SQLITE
    registerProvider(QStringLiteral("sqlite"),
                     [](const DataSourceURI &uri, QString *error) {
                         return SqliteDataProvider::fromUri(uri, error);
                     });
    registerCatalogProvider(QStringLiteral("sqlite"),
                            [](const DataSourceURI &uri, QString *error)
                                -> std::unique_ptr<DataProviderCatalog> {
        return SqliteDataProvider::createCatalog(uri, error);
    });
#endif
}

bool DataProviderRegistry::registerProvider(const QString &key, Factory factory)
{
    const QString normalized = normalizedKey(key);
    if (normalized.isEmpty() || !factory)
        return false;
    mFactories.insert(normalized, std::move(factory));
    return true;
}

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

bool DataProviderRegistry::unregisterProvider(const QString &key)
{
    return mFactories.remove(normalizedKey(key));
}

bool DataProviderRegistry::contains(const QString &key) const
{
    return mFactories.contains(normalizedKey(key));
}

QStringList DataProviderRegistry::providerKeys() const
{
    QStringList keys = mFactories.keys();
    keys.sort();
    return keys;
}

std::unique_ptr<DataProvider> DataProviderRegistry::createProvider(
    const DataSourceURI &uri, QString *error) const
{
    if (error)
        error->clear();

    if (!uri.isValid()) {
        if (error)
            *error = QStringLiteral("URI 无效或缺少 scheme");
        return nullptr;
    }

    const QString key = normalizedKey(uri.providerKey());
    const auto it = mFactories.constFind(key);
    if (it == mFactories.constEnd()) {
        if (error)
            *error = QStringLiteral("未知的数据源类型: %1").arg(key);
        return nullptr;
    }

    std::unique_ptr<DataProvider> provider = it.value()(uri, error);
    if (!provider) {
        if (error && error->isEmpty())
            *error = QStringLiteral("无法创建数据源: %1").arg(uri.toMaskedString());
        return nullptr;
    }
    return provider;
}

std::unique_ptr<DataProvider> DataProviderRegistry::createProvider(
    const QString &uri, QString *error) const
{
    return createProvider(DataSourceURI(uri), error);
}

} // namespace core
