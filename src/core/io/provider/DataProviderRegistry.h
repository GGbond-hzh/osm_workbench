// ============================================================================
// core/io/provider/DataProviderRegistry.h —— Provider 工厂注册表
//
// 职责：按 DataSourceURI 的 scheme（providerKey）分发到具体 Provider 的
//       创建函数。表可以由宿主持有（应用里唯一一份由 AppController 持有）；
//       也可构造空表用于测试或嵌入自定义 Provider。
// 用法（应用代码）：
//   QString error;
//   auto provider = registry.createProvider(          // registry 由宿主传入
//       QStringLiteral("memory:?crs=EPSG:4326&field=name:String"), &error);
// 用法（仅测试）：DataProviderRegistry::instance() 见下方注释。
// 语义：
//   - key 大小写不敏感，统一转小写；
//   - 重复注册覆盖旧工厂（应用可替换内置实现），空 key/空工厂直接拒绝；
//   - 创建失败返回 nullptr，原因写入 error（工厂未写时给通用说明）。
// 线程安全：注册只在启动阶段单线程进行；注册完成后的 createProvider 只读，
//       可并发调用（工厂本身需线程安全，内置工厂只在调用线程建对象）。
// ============================================================================

#pragma once

#include "osmcore_export.h"

#include "DataSourceURI.h"

#include <QtCore/qhash.h>
#include <QtCore/qstring.h>
#include <QtCore/qstringlist.h>

#include <functional>
#include <memory>

namespace core {

class DataProvider;
class DataProviderCatalog;

class OSM_CORE_EXPORT DataProviderRegistry
{
public:
    /** 工厂：解析 URI（Provider 自定义参数）并创建实例。失败返回 nullptr。 */
    using Factory = std::function<std::unique_ptr<DataProvider>(const DataSourceURI &,
                                                                QString *error)>;

    using CatalogFactory =
        std::function<std::unique_ptr<DataProviderCatalog>(const DataSourceURI &, QString *error)>;

    /** 空注册表（测试用）；内置 Provider 由 registerBuiltinProviders() 加入。 */
    DataProviderRegistry() = default;

    /** 全局实例：首次访问时注册内置 Provider。
     *
     *  **仅测试与单模块场景使用**。应用代码（尤其是将来的插件）必须改用
     *  宿主注入的实例：函数内 static 在"库被链接进多个模块"时会各持一份，
     *  插件注册的 Provider 写进自己的副本，主程序永远看不见。
     *  可执行程序的唯一宿主是 AppController::providerRegistry()。 */
    static DataProviderRegistry &instance();

    /** 注册/覆盖 key 对应的工厂；key 为空或 factory 为空返回 false。 */
    bool registerProvider(const QString &key, Factory factory);
    /** 移除注册；不存在返回 false。 */
    bool unregisterProvider(const QString &key);

    /** 是否为已注册的 providerKey（大小写不敏感）。 */
    bool contains(const QString &key) const;
    /** 已注册的 key 列表（小写、升序）。 */
    QStringList providerKeys() const;

    bool registerCatalogProvider(const QString &key, CatalogFactory factory);
    QStringList catalogProviderKeys() const;
    std::unique_ptr<DataProviderCatalog> createCatalog(const DataSourceURI &uri,
                                                       QString *error = nullptr) const;
    std::unique_ptr<DataProviderCatalog> createCatalog(const QString &uri,
                                                       QString *error = nullptr) const;

    /** 按 uri.providerKey() 创建；scheme 缺失/未知/工厂失败均返回 nullptr。 */
    std::unique_ptr<DataProvider> createProvider(const DataSourceURI &uri,
                                                 QString *error = nullptr) const;
    /** 便捷重载：先解析字符串再创建。 */
    std::unique_ptr<DataProvider> createProvider(const QString &uri,
                                                 QString *error = nullptr) const;

    /** 注册内置 Provider（重复调用会覆盖）：memory、postgresql/postgres，
     *  编译了 SQLite 支持时还有 sqlite。 */
    void registerBuiltinProviders();

private:
    QHash<QString, Factory> mFactories;
    QHash<QString, CatalogFactory> mCatalogFactories;
};

} // namespace core
