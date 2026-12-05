# 插件系统设计（v1）

> 面向插件作者的实操文档见 [插件开发指南](../plugin-development.md)。

- 日期：2026-12-03
- 状态：**已实施**（v1 完成，test 50/50）
- 相关计划：`docs/superpowers/plans/2026-12-03-plugin-system.md`
- 目标代码（新建）：
  - `src/core/osmcore_export.h`
  - `src/core/plugin/{buildkey.h,pluginmetadata.h,host.h,iplugin.h}`
  - `src/app/plugin/{apppluginhost.h,apppluginhost.cpp,pluginmanager.h,pluginmanager.cpp}`
  - `src/app/ui/actionregistry.h`（新增，无 .cpp）
  - `plugins/example/`（示例插件）
- 影响代码（改造）：`src/core/CMakeLists.txt`、`src/app/appcontroller.{h,cpp}`、
  `src/app/browser/browserworker.{h,cpp}`、`src/app/ui/docks/browserdock.{h,cpp}`、
  `src/app/vectorlayers.{h,cpp}`、`src/app/ui/featurecatalog.{h,cpp}`、
  `src/app/ui/mainwindow.cpp`、`src/app/main.cpp`、`src/cli/main.cpp`、
  `tests/CMakeLists.txt`、顶层 `CMakeLists.txt`

## 0. 结论

能做。但真正的成本不在「加载 DLL」——`QPluginLoader` 那部分只有一百多行；
成本在两件容易被忽略的事：

1. `osm_core` 是静态库，插件 DLL 一并链接它就会得到**两份静态数据**；
2. `DataProviderRegistry` 用函数内 `static` 做单例，插件注册的 Provider
   **写进自己那份副本**，主程序永远看不见。

这两条不解决，插件 DLL 能加载、能执行、日志一切正常，但注册的东西全部失效。
第 1 条决定能不能装插件，第 2 条决定插件有没有用。

## 1. 目标

- 用一个独立 DLL 给程序加功能，不改主工程源码、不重新编译主程序。
- 插件能贡献两类东西：
  - **数据源**：新的 `DataProvider` / `DataProviderCatalog` scheme；
  - **功能项**：一条出现在「工具」菜单里的命令（有 id、标题、快捷键）。
- 插件出问题不能拖垮主程序：加载失败、初始化失败、ABI 不匹配都必须能
  报出来，并且继续启动。
- **v1 只有 GUI 加载插件**（CLI 保持基本功能，不加载插件）。接口仍放
  `src/core/plugin/` 且只依赖 QtCore——不是为了让 CLI 现在就用，而是让将来加
  CLI 支持时不必改 ABI（理由见 7.9）。

## 2. 非目标（v1 明确不做）

| 不做 | 原因 |
|------|------|
| 热卸载 / 重载 | DLL 卸载后插件创建的 `QObject`、静态对象、信号连接全部悬垂，崩溃难以复现 |
| 脚本插件（QJSEngine） | 需要引入 `Qt6::Qml`，为跑脚本拉一整个模块不划算 |
| CLI 加载插件 | v1 插件只能贡献 Provider 与菜单命令：Provider 只有 GUI 浏览器在用，菜单命令本身是 GUI 概念。CLI 加载插件买不到任何能力，却要为此把 app 侧源码编进 `osm_cli`（见 7.9） |
| 插件市场 / 签名 / 沙箱 | 与本期目标无关 |
| 插件注入自定义停靠面板 | 需要 `IGuiPlugin` 与 `PluginUiContext`，等 v2；v1 只给功能项 |
| ~~插件访问"当前打开的数据"~~ | v2 已补：`Host::layers()` 给图层清单（只读），`Host::addLayerFromProvider()` 让插件把结果加进画布；仍不暴露图层对象本身 |

## 3. 现状盘点

下面每一条都是在本仓库里核过的事实，不是推测：

| 事实 | 位置 | 对插件的影响 |
|------|------|--------------|
| `osm_core` 是 `STATIC` | `src/core/CMakeLists.txt:13` | 每个链接它的模块各持一份静态数据 |
| `instance()` 用函数内 `static` | `src/core/io/provider/DataProviderRegistry.cpp:28` | 插件注册的 Provider 进不了主程序的表 |
| core 内部**没有**任何地方调用 `instance()` | 全库 grep，仅定义处出现 | 去单例只需改 app 层 5 处，成本小 |
| `ThemeManager` 在 app 内 | `src/app/ui/thememanager.h` | 插件 DLL 链接不到 exe 符号，不存在"两份主题"；v1 插件不参与主题 |
| core 有 4 个 `Q_OBJECT` 类 | `DataProvider` / `MemoryDataProvider` / `PostgresDataProvider` / `SqliteDataProvider` | 改 SHARED 时必须显式导出，否则缺 `staticMetaObject` 与 vtable |
| `FeatureCatalog::all()` 返回静态 `QVector` | `src/app/ui/featurecatalog.cpp:513` | 运行期不能追加 |
| 「工具」菜单由 `menuPath` 数据驱动 | `src/app/ui/mainwindow.cpp:407-430` | 插件功能项只要 `menuPath` 含 `/`，菜单**自动出现**，不用改 `buildMenus()` |
| 文件/编辑/视图/帮助菜单硬编码 `addAction` | `src/app/ui/mainwindow.cpp:312-449` | 插件功能项统一进「工具/<分组>」，不往这四个菜单塞 |
| `m_handlers` 构造期固定 | `src/app/ui/mainwindow.h:251` | 插件处理器需要一个跨构造期可写的注册表 |
| 全项目无 `QPluginLoader` / `Q_DECLARE_INTERFACE` | grep 0 命中 | 从零搭，无历史包袱 |
| `osm_cli` 完全不碰 `DataProvider` | `src/cli/main.cpp` 无相关引用；`src/cli/CMakeLists.txt:11` 只链 `Qt6::Core` | 砍掉 CLI 插件**当前零损失**，见 7.9 |

## 4. 根因

准确的说法不是"静态链接有害"，而是：

> **库里有可变全局状态，同时库被链接进多个模块。**

两件事只要断一件就安全，因此有两条正交的修法：

- **让模块唯一**：`osm_core` 改 `SHARED`，全进程只有一份 registry；
- **让状态唯一**：把 registry 的所有权移到 `AppController`，插件通过指针拿到它，
  不再有任何 `instance()` 被插件调用。

v1 两条都做。只做前者，插件里若仍有人写 `DataProviderRegistry::instance()`
就会继续踩坑（函数内 static 在 SHARED 模式下恰好正确，但 `instance()`
这个入口天然鼓励错误用法）；只做后者，core 的其他静态数据（将来新增的）
仍然会分裂。两条合起来才是"结构上不可能出错"。

## 5. 方案对比

| 方案 | 第三方可分发 | ABI 风险 | 改动量 | CLI 能用 | 结论 |
|------|--------------|----------|--------|----------|------|
| A 进程内扩展点（无 DLL） | 否 | 无 | 小 | 是 | **第 1 步做**，是 B 的地基 |
| B `osm_core` SHARED + Qt 插件 | 是 | 中（同工具链） | 中 | 是 | **v1 目标** |
| C 静态插件（源码编进 exe） | 否 | 无 | 小 | 是 | 降级预案：ABI 折腾不动时退回 |
| D 脚本插件 | 是 | 无 | 大 | 是 | 否，需引入 `Qt6::Qml` |

选 B，按 A → B 顺序实施。A 单独就有价值：它把"注册一个功能"从"改三个文件"
变成"调一个函数"，B 的接口形状也是从 A 里长出来的。

## 6. 分层

```
L0 扩展点（进程内，无 DLL）
   FeatureCatalog::registerFeature()      功能项可追加
   ActionRegistry                         功能项处理器
   AppController::providerRegistry()      注册表所有权归宿主

L1 核心插件（DLL，只依赖 QtCore，仅 GUI 加载）
   core::plugin::IPlugin + Host           数据源 / 功能项注册
   PluginManager                          扫描 · 校验 · 加载 · 失败隔离

L2 GUI 扩展（v1 不做）
   IGuiPlugin + PluginUiContext           自定义停靠面板、访问当前文档
```

接口定义放 `src/core/plugin/`、**只依赖 QtCore**，v1 的直接收益是插件的注册阶段
天然碰不到界面（注册与界面解耦），长期收益是将来 `osm_cli` 要加载插件时不用改 ABI。
任何 `QWidget` 出现在 L1 接口里，这条路就永久堵死了——所以要有机器守门（见 7.9）。

## 7. 关键设计决策

### 7.1 注册表所有权归 AppController

```cpp
// src/app/appcontroller.h
#include "io/provider/DataProviderRegistry.h"

public:
    core::DataProviderRegistry &providerRegistry() { return m_providerRegistry; }
    const core::DataProviderRegistry &providerRegistry() const { return m_providerRegistry; }
private:
    core::DataProviderRegistry m_providerRegistry;   // 构造时 registerBuiltinProviders()
```

`DataProviderRegistry` 的默认构造函数本来就产出空表（`instance()` 只是
"空表 + `registerBuiltinProviders()`"），所以这一步不需要动 core 一行代码。

线程模型：插件注册只发生在启动阶段（`main()` 里，主线程），
运行期 `BrowserWorker` 只调用 `createProvider` / `createCatalog` 等 const 方法。
因此把指针交给 worker 线程是安全的——但**注册动作绝不能在 worker 线程做**，
这一点写在 `AppPluginHost` 的类注释里。

`instance()` 保留，标注为"仅测试与单模块场景"，生产路径不再调用。

### 7.2 功能目录：追加 + 冻结

```cpp
class FeatureCatalog {
public:
    static const QVector<FeatureSpec> &all();
    /** 启动阶段追加插件功能项；冻结后返回 false（并 qWarning）。 */
    static bool registerFeature(const FeatureSpec &spec);
    /** 加载完插件后调用一次，之后 all() 不再变化。 */
    static void freeze();
    static bool frozen();
};
```

**为什么需要 `freeze()`**：`find()` 返回的是指向容器元素的指针，
`RoadmapDock`、`ToolboxDock` 都按指针用。`QVector` 追加会重新分配，
指针全部失效。冻结把"只在启动期可变"从约定变成运行期保证。

**追加项不做全局排序**（实施时修正了初版设计）：`FeatureSpec::order` 只表示
"同一父路径内的顺序"，内置条目里 `order=10/20/30` 是各分组内部用的。
若按 `order` 全局 `sort`，会把内置条目按 10、20、30 的序列跨分组打散，
「工具」菜单的分组顺序和路线图面板的排列都会变。插件项按注册顺序追加在末尾，
同一插件分组内顺序自然正确——**不要排序**。

冻结前必须完成两件事的顺序：`PluginManager::loadAll()` → `FeatureCatalog::freeze()`
→ 构造 `MainWindow`（`buildActions()` 读 `all()`）。

### 7.3 功能处理器：ActionRegistry

`MainWindow::m_handlers` 是成员，插件在 `MainWindow` 构造前就要注册处理器，
拿不到它。因此新增一个 app 层的小注册表：

```cpp
// src/app/ui/actionregistry.h
namespace app {
class ActionRegistry {
public:
    static ActionRegistry &instance();          // app 是唯一模块，不会分裂
    void registerHandler(const QString &id, std::function<void()> handler);
    bool hasHandler(const QString &id) const;
    std::function<void()> handler(const QString &id) const;
private:
    QHash<QString, std::function<void()>> m_handlers;
};
}
```

**内置处理器不搬进来**（实施时修正了初版设计）：内置 lambda 捕获了
`MainWindow *this`，生命周期与窗口绑定。放进全局表后，同时存在两个窗口时
（`tst_projectworkflow` 就会串行建多个）后注册的会覆盖前者的 `this`，
触发旧窗口的菜单会调到新窗口上——这类 bug 只在测试里偶发，极难查。

因此两类处理器各走各的路由，`triggerFeature()` 先查窗口成员、再查注册表：

```cpp
if (const auto it = m_handlers.constFind(id); it != m_handlers.constEnd())
    (*it)();                                   // 内置：跟着窗口走
else if (const auto h = ActionRegistry::instance().handler(id))
    h();                                       // 插件：进程级
else
    qWarning(...);                             // 目录标了已实现却没人接
```

单例本身是安全的：`src/app` 只编进 `osm_workbench` 一个可执行目标，
不存在第二份。这点与 core 里的单例性质不同，不要一概而论。

### 7.4 只有一个插件接口

原本考虑 core/app 两个接口（`IPlugin` + `IGuiPlugin`），v1 收敛为一个：

- 功能项注册走 `Host::registerFeature(FeatureContribution, handler)`，
  `FeatureContribution` 定义在 core 侧（纯数据、QtCore）；
- app 的 `AppPluginHost` 负责把它转成 `app::FeatureSpec` 写进 `FeatureCatalog`，
  同时把 handler 写进 `ActionRegistry`；
- 插件因此完全不需要 `#include` 任何 app 头文件，也就不需要链接 exe 的符号。

代价：v1 的插件命令拿不到"当前数据"。这是刻意的边界，v2 再加
`Host::currentDocument()` 与 `IGuiPlugin`。

### 7.5 快捷键在接口里用 `QString`

`QKeySequence` 在 `Qt6::Gui` 里，而 `core::plugin` 只允许依赖 `QtCore`。
接口里传 `"Ctrl+Shift+K"` 这样的字符串，由 `AppPluginHost` 转成
`QKeySequence`。同理，接口里不出现 `QIcon`、`QPixmap`，只给 `iconKey`
（对应 `app::makeIcon()` 的 key）。

### 7.6 ABI 校验必须自己做

`QPluginLoader` 只校验 Qt 版本与 IID。它**不校验**：

- MSVC 工具链版本（`_MSC_VER`）；
- 运行库（`/MD` 与 `/MDd` 混用必崩，而且崩在很随机的时刻）；
- C++ 标准库版本；
- 主程序版本。

因此插件元数据里带一个 `BuildKey`，加载前逐字段比对，不一致直接拒绝并
把原因写进日志。宁可"插件没加载"，不要"加载后偶发崩溃"。

### 7.7 加载顺序与失败隔离

- 扫描 `plugins/*.dll`，按文件名排序（顺序稳定，问题可复现）；
- 每个插件独立 try/catch（`initialize()` 里抛异常只影响自己）；
- 失败分类记录：`Loaded` / `SkippedAbiMismatch` / `NotAPlugin` / `InitFailed` /
  `LoadFailed`，启动后可查询，GUI 写进事件日志面板（v1 没有 CLI 出口，见 7.9）。

### 7.8 不做热卸载

`QPluginLoader::unload()` 之后，插件创建的 `QObject`、注册的 `std::function`
捕获的 `this`、静态对象全部悬垂。卸载安全的代价（引用计数、弱引用回调、
插件对象全部由宿主代管）远超收益。v1 加载后一直存活到进程退出。

### 7.9 CLI 不加载插件——损失为零，但接口仍留在 core

先看 v1 插件到底能贡献什么：

| 扩展点 | 谁在用 | CLI 是否需要 |
|--------|--------|--------------|
| `DataProvider` / Catalog | 只有 GUI 的浏览器面板 | 否——`osm_cli` 全文件 grep 不到 `DataProvider` |
| 功能项（菜单命令） | GUI 菜单/工具栏 | 否——菜单本身是 GUI 概念 |

也就是说，**CLI 加载插件今天一点收益都没有**。而代价是实打实的：`PluginManager`
和 `AppPluginHost` 在 `src/app`，要让 CLI 用就得把 app 侧源码编进 `osm_cli`，
等于把 `osm_cli` 从"只依赖 `Qt6::Core` 的薄前端"变成"半个 GUI 程序的宿主"。
这笔交换不划算。

那为什么接口还放 `src/core/plugin/`、还守着 QtCore 依赖？

1. **零成本**。代价只是快捷键用 `QString` 而不是 `QKeySequence`，转换在
   `AppPluginHost` 里一行 `QKeySequence(spec.shortcut)`。若为此把接口挪到 app，
   唯一收益是省掉这行转换。
2. **留门不开门**。将来真要做"批量流水线用插件加质检规则"，`osm_cli` 只需
   加二十行 `loadAll`，ABI 一个字节都不用改。挪到 app 就得重做一次接口。
3. **反向约束**。接口在 core 里，等于强制插件的注册阶段不碰界面——正好符合
   "注册与界面解耦"的意图。

代价是这条纪律失去了"CLI 要用"这个现实理由支撑，容易被人当成教条删掉。
因此守门方式改成一条机器检查：

```cmake
# tests 里加一条，grep src/core/plugin 下是否出现 QtGui/QtWidgets/QWidget
```

**一个必须记下的产品含义**：v1 之后如果插件扩展点增加到"质检规则"，
CLI 与 GUI 对同一份数据的检查结果会不一致。到那时要么让 CLI 也加载插件，
要么明确规定"插件规则只在 GUI 生效"。v1 还没这个问题，但别忘掉。

## 8. 接口草案

```cpp
// src/core/plugin/buildkey.h
#pragma once
#include <QtCore/qglobal.h>
#include <QtCore/qstring.h>

namespace core::plugin {

struct BuildKey {
    quint32 qtVersion      = QT_VERSION;   // 0x060A01
    quint32 msvcVersion    = 0;            // _MSC_VER；非 MSVC 为 0
    bool    debugBuild     = false;        // /MDd 与 /MD 不可混用
    quint32 projectVersion = 0;            // OSM_WB_VERSION_NUMBER

    bool operator==(const BuildKey &other) const;
    bool operator!=(const BuildKey &other) const { return !(*this == other); }
    QString toString() const;              // "Qt 6.10.1 / MSVC 1943 / release / 0.1.0"
};

} // namespace core::plugin
```

```cpp
// src/core/plugin/host.h
#pragma once
#include "plugin/buildkey.h"
#include <QtCore/qstring.h>
#include <functional>

namespace core { class DataProviderRegistry; }

namespace core::plugin {

/** 插件可以贡献的功能项。全部字段为纯数据，避免把 QtGui 拖进 core。 */
struct FeatureContribution {
    QString id;          // 全局唯一，建议 "vendor.plugin.command"
    QString title;       // 菜单显示的完整名
    QString menuPath;    // 必须含 '/'，如 "插件/示例"；第一段固定进「工具」菜单
    QString shortcut;    // "Ctrl+Shift+K"，空表示无
    QString summary;     // 状态栏与工具提示
    QString iconKey;     // 传给 app::makeIcon()；空表示无图标
    int order = 100;     // 同组排序，内置功能用 0-99
};

class Host
{
public:
    virtual ~Host() = default;

    /** 全局唯一的 Provider 注册表。注册新 scheme 的唯一入口。 */
    virtual DataProviderRegistry &providers() = 0;

    /** 注册一条命令。handler 在 GUI 主线程被调用；CLI 下不会被调用。 */
    virtual bool registerFeature(const FeatureContribution &spec,
                                 std::function<void()> handler,
                                 QString *error) = 0;

    virtual void log(const QString &message) = 0;
    virtual void warn(const QString &message) = 0;
    virtual BuildKey buildKey() const = 0;
};

} // namespace core::plugin
```

```cpp
// src/core/plugin/iplugin.h
#pragma once
#include "plugin/host.h"
#include <QtCore/qobject.h>

namespace core::plugin {

struct PluginMetadata {
    QString id;            // "org.example.stats" —— 与 BuildKey 一起决定能否加载
    QString name;          // "示例插件"
    QString version;       // "1.0.0"
    QString vendor;
    QString description;
    BuildKey buildKey;
};

class IPlugin
{
public:
    virtual ~IPlugin() = default;
    virtual PluginMetadata metadata() const = 0;
    /** 失败返回 false 并写 error；返回值不影响主程序启动。 */
    virtual bool initialize(Host *host, QString *error) = 0;
    virtual void shutdown() = 0;
};

} // namespace core::plugin

Q_DECLARE_INTERFACE(core::plugin::IPlugin, "org.osmworkbench.core.IPlugin/1")
```

`PluginManager` 的公开面（app 层）：

```cpp
namespace app {
class PluginManager
{
public:
    enum class Status { Loaded, NotAPlugin, AbiMismatch, InitFailed, LoadFailed };
    struct Entry {
        QString file; QString id; QString name; QString version;
        Status status; QString message; BuildKey buildKey;
    };

    static PluginManager &instance();
    /** 依次加载目录下的插件；返回成功加载的数量。可重复调用（内部去重）。 */
    int loadAll(const QString &directory, core::plugin::Host *host);
    QStringList searchPaths() const;          // exe/plugins + OSM_WB_PLUGIN_PATH
    const QVector<Entry> &entries() const;
};
}
```

## 9. CMake 与部署

### 9.1 core 改 SHARED

```cmake
add_library(osm_core SHARED ${OSM_CORE_SOURCES})
target_compile_definitions(osm_core PRIVATE OSM_CORE_LIBRARY)
target_include_directories(osm_core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
set_target_properties(osm_core PROPERTIES WINDOWS_EXPORT_ALL_SYMBOLS ON)
```

**实施采用混合导出策略**（初版设计说"必须全显式、不要用 `WINDOWS_EXPORT_ALL_SYMBOLS`"，
实测后修正为下面这样）：

| 符号类型 | 做法 | 理由 |
|----------|------|------|
| 自由函数（约上百个：解析、导出、质检、清洗） | 交给 `WINDOWS_EXPORT_ALL_SYMBOLS` 生成 .def | 逐个加宏收益极低，且漏一个就是一次链接失败 |
| 类的静态数据（QObject 的 `staticMetaObject`、vtable） | 必须显式 `OSM_CORE_EXPORT` | .def 对数据符号不足：使用方没有 `dllimport` 时会解析到本地副本或直接报未解析 |

实测 DLL 导出 8015 个符号，`staticMetaObject@DataProvider` 等均在导出表内；
app / cli / 全部测试链接通过，不需要给自由函数加任何宏。

已加 `OSM_CORE_EXPORT` 的类（`src/core/io/provider/`，共 9 个）：
`DataProvider`、`DataProviderCatalog`、`DataProviderRegistry`、`DataSourceURI`、
`FeatureIterator`、`FeatureIteratorBackend`、`MemoryDataProvider`、
`PostgresDataProvider`、`SqliteDataProvider`。

**由此产生的纪律**：以后在 core 里新增**带静态数据成员或虚函数**的类，
必须显式加 `OSM_CORE_EXPORT`；只有成员函数时不需要。判断办法是链接失败时
出现的符号名——以 `?staticMetaObject@` / `??_7`（vtable）开头就是这一类。
`Feature`、`Fields`、`Geometry` 等纯函数类暂未加宏，等插件真要用时再补。

**产物位置**：DLL 与 exe 由同一生成器输出到同一目录（Ninja: `build/<preset>/`，
VS 多配置: `build/<preset>/<Config>/`），因此不需要额外的 POST_BUILD 拷贝；
`install(TARGETS)` 已把 `osm_core` 加进安装列表。

### 9.2 插件目标

**插件源码不放在主仓库**。插件只需要 `src/core` 的头文件与 `osm_core.lib`，
没必要让它跟着主程序一起版本管理；主仓库也不必为编插件多一个开关。实际做法是
一个独立工程（本机在 `D:\osm_workbench_plugins`，见下），通过三个缓存变量对接
主程序，仓库里不出现任何本机绝对路径。

插件工程的 CMake 核心部分：

```cmake
# osm_core 是共享库：用导入目标，不重复编 core 的源码
add_library(osm_core SHARED IMPORTED)
set_target_properties(osm_core PROPERTIES
    IMPORTED_IMPLIB "${OSM_WB_BUILD_DIR}/src/core/osm_core.lib"
    IMPORTED_LOCATION "${OSM_WB_BUILD_DIR}/osm_core.dll"
    INTERFACE_INCLUDE_DIRECTORIES "${OSM_WB_SOURCE_DIR}/src/core"
    # BuildKey 里的版本号来自这个宏，漏了会让 ABI 校验永远失败
    INTERFACE_COMPILE_DEFINITIONS "OSM_WB_VERSION_NUMBER=${OSM_WB_VERSION_NUMBER}")

add_library(osm_plugin_example MODULE exampleplugin.cpp)
target_link_libraries(osm_plugin_example PRIVATE osm_core Qt6::Core Qt6::Widgets)
set_target_properties(osm_plugin_example PROPERTIES
    PREFIX ""
    RUNTIME_OUTPUT_DIRECTORY "${OSM_WB_PLUGIN_OUTPUT_DIR}")   # 默认 <构建目录>/plugins
```

`MODULE` 而不是 `SHARED`：插件不被其他目标链接，语义正确且不生成导入库。
`RUNTIME_OUTPUT_DIRECTORY` 必须设——DLL 平台上 `.dll` 是运行时产物，
只设 `LIBRARY_OUTPUT_DIRECTORY` 在 Windows 不生效。

配置插件工程时有两个容易卡住的点：

- 需要 `rc.exe` 与 `mt.exe`（Windows SDK）。用 `-C local-cache.cmake` 把
  `CMAKE_RC_COMPILER` / `CMAKE_MT` 写进初始缓存，避免在命令行上传带空格的路径。
- 链接错误 `无法访问 private 成员 CoordinateReferenceSystem::CoordinateReferenceSystem`
  是正常的：构造要走 `fromAuthId()` / `fromEpsgCode()`。

**端到端测试的开关**：`tst_pluginhost` 从环境变量 `OSM_WB_TEST_PLUGIN_DIR` 读插件
目录，未设置时 QSKIP。这样仓库保持自包含，同时不会出现"测试绿了但其实没测插件"
的假象——想看真结果就设变量再跑：

```bash
set OSM_WB_TEST_PLUGIN_DIR=<构建目录>\plugins
ctest --test-dir build/ninja-release -R tst_pluginhost
```

### 9.3 部署

- 构建期：用现有 `osm_deploy_runtime_dlls()` 机制（或新增
  `osm_copy_core_dll(target)`）把 `osm_core.dll` 拷到 `$<TARGET_FILE_DIR:target>`。
  **不要假定 exe 与 exe 同目录**——Ninja 与 VS 多配置的产物布局不同，
  一律用生成器表达式 `$<TARGET_FILE_DIR:...>`。
- 测试：所有链接 `osm_core` 的测试目标都要拿到 DLL。优先"拷到测试 exe 同目录"，
  其次是给 `ctest` 的 `ENVIRONMENT PATH` 前面加上 `$<TARGET_FILE_DIR:osm_core>`
  （见 `tests/CMakeLists.txt:344-374` 已有的机制）。
- 安装：`install(TARGETS osm_workbench osm_cli osm_core …)`，
  插件目录 `install(DIRECTORY ... DESTINATION plugins)`。
- 插件搜索路径：`<exe目录>/plugins`，可用环境变量 `OSM_WB_PLUGIN_PATH` 覆盖
  （测试与开发都用它，避免往源码树里拷 DLL）。

#### 9.3.1 坑：core 改 DLL 后，libpq 成了启动硬依赖

实施 Task 3 后出现一个很迷惑的现象：**双击 exe 没反应，`scripts\run.bat` 却正常**。

原因不是"共享库坏了"，而是依赖关系的位置变了。`osm_core` 链接 libpq（PostgreSQL
导出），静态库时代这份依赖藏在 exe 里，Windows 会顺着 `PATH` 找；改成 DLL 后，
`osm_core.dll` 的导入表里直接写了 `libpq.dll`，**加载 DLL 时就要解析**，找不到
整个进程起不来（在双击场景下表现为"点了没反应"，没有控制台也就没有错误信息）。

`run.bat` 之所以正常，是因为它把 `%OSM_PG_ROOT%\bin` 追加进 `PATH` 了。

处理办法（`src/core/CMakeLists.txt`）：把 libpq 及其依赖闭包一起部署到 exe 同目录。
**注意闭包不止一层**：

```
libpq.dll → gssapi64.dll → krb5_64.dll / k5sprt64.dll / comerr64.dll
```

少拷一个 `krb5_64.dll`，症状与少拷 `libpq.dll` 完全一样（都是加载期失败），
很容易误判成"改了没用"。定位方法是逐层 `dumpbin /DEPENDENTS`，或跑一个
"只给 System32 的 PATH"的冒烟测试——控制台程序（`osm_cli`）能跑通，说明依赖齐了。

注意：`dumpbin /DEPENDENTS` 的输出里会混进大量 `api-ms-win-*` / `ext-ms-*`
（API Set，虚拟的，磁盘上没有对应文件）以及 `wpaxholder.dll` 之类的 Windows 可选
组件，这些"缺失"是正常的，不要照着去拷。

## 10. 错误处理与用户可见反馈

| 场景 | 行为 |
|------|------|
| 插件目录不存在 | 静默跳过（正常安装可能没有插件） |
| DLL 不是 Qt 插件 | 记录 `NotAPlugin`，忽略，不报错弹窗 |
| BuildKey 不匹配 | 记录 `AbiMismatch` + 双方 BuildKey 文本，GUI 事件日志一条警告 |
| `initialize()` 返回 false / 抛异常 | 记录 `InitFailed` + error，继续加载下一个 |
| 插件注册了重复的功能 id | `registerFeature` 返回 false，`AppPluginHost` 记警告，保留内置项 |
| 插件注册了带 `/` 以外 `menuPath` 的项 | 拒绝（否则不会出现在任何菜单里，属于插件 bug） |

启动后 GUI 在事件日志面板输出一行汇总（"已加载 2 个插件，1 个被跳过"），
完整表格放在「帮助 → 插件信息」对话框里（文件名 / id / 版本 / 状态 / 原因）。
CLI 不加载插件，因此没有对应输出——这是 v1 的刻意取舍，见 7.9。

## 11. 验收标准

1. `tst_pluginhost` 能从构建目录加载示例插件，状态 `Loaded`，并通过
   `createProvider("demo:…")` 取到插件注册的 Provider（不再依赖 CLI 冒烟）。
2. 同一个用例里断言插件的功能项已进入 `FeatureCatalog`、处理器已进入
   `ActionRegistry`。
3. GUI「工具 → 插件 → 示例」出现菜单项，点击后有可见效果。
4. 故意把插件 BuildKey 改错（改 `_MSC_VER` 或 Debug/Release），
   主程序正常启动、插件被拒绝、日志有明确原因。
5. `ctest` 全绿；`scripts\build.bat` 后双击 `osm_workbench.exe` 不报缺 DLL；
   `osm_cli` 的行为与改造前完全一致（不加载插件、不新增依赖）。
6. 全部改造完成后，`grep -rn "DataProviderRegistry::instance" src` 只剩
   定义处与测试——生产路径零单例调用。

## 12. 风险与对策

| 风险 | 触发条件 | 对策 |
|------|----------|------|
| 导出符号漏了 | 插件链接报 `unresolved external symbol` | 按第 9.1 表逐类补宏；`dumpbin /exports osm_core.dll` 对照 |
| Debug/Release 混用 | 手滑拿 Release 插件塞进 Debug 主程序 | BuildKey 校验，第 7.6 |
| 插件崩溃拖垮主程序 | 插件代码有 bug | v1 接受（同进程无法隔离）；文档写明"插件质量由插件作者负责" |
| 单例残留导致注册失效 | 有人在新代码里写回 `instance()` | 验收标准 6 的 grep 守门；`instance()` 注释标注"仅测试" |
| 测试目标找不到 DLL | 未拷贝、PATH 未加 | 统一走 `$<TARGET_FILE_DIR>`；CI 上先跑 `ctest` 验证 |
| 插件依赖第三方 DLL | 插件自带依赖 | 文档约定：插件自己的依赖放 `plugins/` 同目录 |
| `core/plugin` 悄悄长出 QtGui 依赖 | CLI 不加载插件后，"为什么不能依赖 GUI"失去现实约束 | 加一条 grep 断言（7.9）；代码审查时把这条当硬规则 |
| 将来 CLI 与 GUI 结果不一致 | 插件扩展点增加到质检规则 | v1 无此问题；扩展示时先决定"CLI 是否也加载插件"，别默认 GUI-only |
