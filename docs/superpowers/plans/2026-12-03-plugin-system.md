# 插件系统实现计划（v1）

> **For agentic workers:** 按 Task 顺序执行，每个 Task 结束必须 `ctest` 全绿再提交。
> 步骤用 checkbox（`- [ ]`）跟踪。Task 1-2 是纯重构、不改行为；Task 3 改构建形态；
> Task 4-6 才引入插件。**不要跳过 Task 1-2 直接做 DLL**，否则会在"插件注册无效"
> 这类无报错问题上耗掉大量时间。

**Goal:** 让 GUI 支持第三方 DLL 插件：插件可注册数据源（Provider）与功能项（菜单命令），
加载失败不影响主程序启动。CLI 保持基本功能、不加载插件（理由见设计文档 7.9）。

**Architecture:** 先把 `DataProviderRegistry` 的所有权从全局单例移到 `AppController`，
再把 `FeatureCatalog` 从静态表改成"可追加 + 冻结"，最后把 `osm_core` 改成 `SHARED`
并引入 `core::plugin::IPlugin` + `Host` + `PluginManager`。接口放 `src/core/plugin/`、
只依赖 QtCore——不是为了现在给 CLI 用，而是让将来加 CLI 插件时不必改 ABI。

**Tech Stack:** Qt 6.10 / C++17 / CMake 3.25+ / Qt Test / MSVC 2022 / Windows。

**Spec:** `docs/design/plugin-system.md`

## Global Constraints

- `core::plugin` 下的头文件**只允许** `QtCore`；出现任何 `QtGui`/`QtWidgets` 头即判失败。
- **CLI 不加载插件**：`src/cli` 不得 include `src/app` 的头文件、不得链 `Qt6::Widgets`，
  也不得把 `PluginManager`/`AppPluginHost` 编进去。改动前后 `osm_cli` 行为必须完全一致。
- 生产代码（`src/app`、`src/cli`）中不得再出现 `DataProviderRegistry::instance()`；
  只有 `tests/` 可以调它。
- 插件接口用 `QString` 传快捷键，不用 `QKeySequence`（`QKeySequence` 在 QtGui）。
- 不做热卸载：`QPluginLoader` 对象加载后一直持有到进程退出，不得 `unload()`。
- 所有新类的方法实现放在 `.cpp`，头文件不写大段内联逻辑（与现有代码风格一致）。
- 注释用中文，写"为什么"不写"是什么"；与现有文件的 `====` 文件头风格保持一致。
- 每个 Task 结束：`cmake --build --preset <preset>` + `ctest --test-dir build/<preset> --output-on-failure`。
- 提交信息用英文 conventional 前缀：`refactor:` / `build:` / `feat:` / `test:` / `docs:`。

---

### Task 1: 去掉 `DataProviderRegistry` 全局单例

**Files:**
- Modify: `src/app/appcontroller.h`、`src/app/appcontroller.cpp`
- Modify: `src/app/browser/browserworker.h`、`src/app/browser/browserworker.cpp`
- Modify: `src/app/ui/docks/browserdock.h`、`src/app/ui/docks/browserdock.cpp`
- Modify: `src/app/vectorlayers.h`、`src/app/vectorlayers.cpp`
- Modify: `src/app/ui/mainwindow.cpp`（`buildDocks()` 里 BrowserDock 的构造）
- Modify: `tests/tst_browser.cpp`（8 处构造）、`tests/tst_vectorlayers.cpp`（6 处）、
  `tests/tst_projectworkflow.cpp`（1 处）
- Modify: `src/core/io/provider/DataProviderRegistry.h`（注释：`instance()` 仅测试用）

**Interfaces:**
- Consumes: `core::DataProviderRegistry`（已有，`registerProvider` / `createProvider` / `createCatalog` 不变）
- Produces:
  - `AppController::providerRegistry() -> core::DataProviderRegistry&`（含 const 重载）
  - `BrowserWorker::setProviderRegistry(core::DataProviderRegistry*)`
  - `BrowserDock(QWidget*, const QString &settingsFile, core::DataProviderRegistry*)`
  - `app::buildVectorLayer(const DatabaseTable&, const core::DataProviderRegistry&, std::atomic_bool*)`

- [x] **Step 1: AppController 持有注册表**

`appcontroller.h` 加 include 与成员：

```cpp
#include "io/provider/DataProviderRegistry.h"
// ...
public:
    core::DataProviderRegistry &providerRegistry() { return m_providerRegistry; }
    const core::DataProviderRegistry &providerRegistry() const { return m_providerRegistry; }
private:
    core::DataProviderRegistry m_providerRegistry;
```

`appcontroller.cpp` 构造函数体首行加：

```cpp
m_providerRegistry.registerBuiltinProviders();
```

注意：`DataProviderRegistry()` 默认构造是空表（`instance()` 只是"空表 + 注册内置"），
所以不需要动 core 实现。

- [x] **Step 2: BrowserWorker 拿指针**

`browserworker.h` 加：

```cpp
public:
    /** 必须在 moveToThread 之前调用：worker 全程只读注册表。 */
    void setProviderRegistry(core::DataProviderRegistry *registry) { m_registry = registry; }
private:
    core::DataProviderRegistry *m_registry = nullptr;
```

`browserworker.cpp` 三处替换（第 72、84、97 行）：
`core::DataProviderRegistry::instance()` → `*m_registry`。加防御：
`if (!m_registry) { emit ...error; return; }`（照该函数现有的失败路径写法）。

- [x] **Step 3: BrowserDock 传入注册表**

`browserdock.h` 构造签名改为（参数放最后，保持前两个不变）：

```cpp
explicit BrowserDock(QWidget *parent,
                     const QString &settingsFile,
                     core::DataProviderRegistry *registry);
```

`browserdock.cpp`：
- 保存 `m_registry`；
- 删除「先确保内置 Provider/Catalog 完成惰性注册」那行 `instance()` 调用（第 118 行）；
- 创建 worker 后、`moveToThread` 前调用 `mWorker->setProviderRegistry(m_registry);`。

- [x] **Step 4: 去掉 buildVectorLayer 的隐式单例**

`vectorlayers.h`：

```cpp
VectorLayerResult buildVectorLayer(const DatabaseTable &table,
                                   const core::DataProviderRegistry &registry,
                                   std::atomic_bool *cancel = nullptr);
```

`vectorlayers.cpp` 第 451 行 `instance()` → `registry`。
调用点：
- `src/app/browser/browserworker.cpp:150` → `app::buildVectorLayer(table, *m_registry);`
- `tests/tst_vectorlayers.cpp` 6 处、`tests/tst_projectworkflow.cpp:798` 1 处 →
  加一个文件内辅助函数再改调用：

```cpp
static const core::DataProviderRegistry &testRegistry()
{
    return core::DataProviderRegistry::instance();
}
```

- [x] **Step 5: 接线 MainWindow 与测试**

`mainwindow.cpp:511`：

```cpp
m_browserDock = new BrowserDock(this, QString(), &m_ctrl->providerRegistry());
```

`tests/tst_browser.cpp` 8 处 `BrowserDock dock(nullptr, mIni);` →
`BrowserDock dock(nullptr, mIni, &testRegistry());`（辅助函数同 Step 4）。

- [x] **Step 6: 验证**

```bash
cmake --build --preset ninja-debug
ctest --preset ninja-debug --output-on-failure
grep -rn "DataProviderRegistry::instance" src/
```

预期：测试全绿；grep 只剩 `DataProviderRegistry.cpp` 的定义处。
GUI 手测：打开浏览器 → 展开 SQLite/PostgreSQL 数据库 → 列表与表元数据正常。

**回滚点：** 本 Task 纯重构，无行为变化。若 ctest 有红，优先查 worker 里
`m_registry` 是否为空（构造顺序问题）。

**完成记录（2026-12-03）：** 已实施并通过验证。

- 生产路径零单例：`grep -rn "DataProviderRegistry::instance" src/` 只剩定义处与
  三处"刻意不这么做"的注释；
- 测试侧 17 处调用保留（`tst_browser` 8、`tst_vectorlayers` 6、`tst_browserworker` 3），
  各文件加了一行 `testRegistry()` / `setProviderRegistry(...)` 辅助；
- `ctest --test-dir build/ninja-release`：47/47 通过（含 `tst_browser`、
  `tst_browserworker`、`tst_vectorlayers`、`tst_layers`、`tst_projectworkflow`、
  `tst_sqliteprovider`、`tst_postgresprovider`）。
- 额外发现：`BrowserWorker` 在 `tst_browserworker` 里是直接构造的（3 处），
  不在原计划的调用点清单里，已一并补上 `setProviderRegistry`。

---

### Task 2: 功能目录可追加 + 处理器注册表

**Files:**
- Modify: `src/app/ui/featurecatalog.h`、`src/app/ui/featurecatalog.cpp`
- Create: `src/app/ui/actionregistry.h`
- Modify: `src/app/ui/mainwindow.h`、`src/app/ui/mainwindow.cpp`
- Modify: `src/app/CMakeLists.txt`（新头文件不需要，但若加 .cpp 需登记）
- Modify: `tests/CMakeLists.txt`（`tst_projectworkflow` 走 glob，无需改）

**Interfaces:**
- Produces:
  - `FeatureCatalog::registerFeature(const FeatureSpec&) -> bool`
  - `FeatureCatalog::freeze()` / `FeatureCatalog::frozen() -> bool`
  - `app::ActionRegistry::instance()`、`registerHandler(id, std::function<void()>)`、
    `handler(id) -> std::function<void()>`

- [x] **Step 1: FeatureCatalog 增加追加与冻结**

`featurecatalog.h` 增加三个静态函数（`all()`/`find()`/`byJob()` 签名不变）：

```cpp
    /** 启动阶段追加功能项（插件用）。冻结后返回 false。 */
    static bool registerFeature(const FeatureSpec &spec);
    /** 插件加载完成后调用一次，之后 all() 不再变化。 */
    static void freeze();
    static bool frozen();
```

`featurecatalog.cpp`：

```cpp
const QVector<FeatureSpec> &FeatureCatalog::all()
{
    static QVector<FeatureSpec> kAll = buildAll();
    return kAll;
}

bool FeatureCatalog::registerFeature(const FeatureSpec &spec)
{
    if (s_frozen || spec.id.isEmpty() || !spec.menuPath.contains(QLatin1Char('/')))
        return false;
    QVector<FeatureSpec> &items = const_cast<QVector<FeatureSpec> &>(all());
    for (const FeatureSpec &s : items)
        if (s.id == spec.id)
            return false;              // 重复 id：保留已有（内置优先）
    items.append(spec);
    std::sort(items.begin(), items.end(),
              [](const FeatureSpec &a, const FeatureSpec &b) { return a.order < b.order; });
    return true;
}
```

`freeze()` 置位文件级 `s_frozen`。

**实施修正：不做全局 `std::sort`。** 原设计写的"按 order 排序"是错的：
`order` 只表示同一父路径内的顺序，内置条目里 10/20/30 是各分组内部用的，
全局排序会把它们跨分组打散，直接改变「工具」菜单的分组顺序和路线图的排列。
插件项按注册顺序追加到末尾即可。

关键约束写在注释里：`find()` 返回指向容器元素的指针，追加会导致重分配 →
所以必须在构造 `MainWindow` 之前完成所有追加并 `freeze()`。

- [x] **Step 2: ActionRegistry**

`actionregistry.h`（header-only，放 `src/app/ui/`）：

```cpp
#pragma once
#include <QHash>
#include <QString>
#include <functional>

namespace app {

/** 功能 id → 处理器。放在 app 层用单例是安全的：app 只编进一个可执行目标，
 *  不存在 core 里那种"多模块各一份静态数据"的问题。 */
class ActionRegistry
{
public:
    static ActionRegistry &instance();
    void registerHandler(const QString &id, std::function<void()> handler);
    bool hasHandler(const QString &id) const;
    std::function<void()> handler(const QString &id) const;
private:
    QHash<QString, std::function<void()>> m_handlers;
};

} // namespace app
```

- [x] **Step 3: MainWindow 改用它**

**实施修正：内置处理器留在 `m_handlers`，只让插件走 `ActionRegistry`。**

原设计打算把内置处理器也搬进全局表，问题在于内置 lambda 捕获了 `MainWindow*this`：
同时存在两个窗口时（`tst_projectworkflow` 串行建多个窗口）后注册的会覆盖前者的
`this`，触发旧窗口菜单会调到新窗口上。

所以 `registerHandlers()` 与 `m_handlers` 都保持原样，只改 `triggerFeature()`：

```cpp
if (const auto it = m_handlers.constFind(id); it != m_handlers.constEnd()) {
    (*it)();
    return;
}
if (const auto pluginHandler = ActionRegistry::instance().handler(id)) {
    pluginHandler();
    return;
}
qWarning("功能 %s 标记为已实现，但未在 registerHandlers() 或插件中注册处理器", ...);
```

- [x] **Step 4: 验证**

```bash
ctest --preset ninja-debug --output-on-failure
```

GUI 手测三处：①「工具」菜单分组与顺序不变；② 功能路线图面板（RoadmapDock）
条目不变；③ 任一命令可点击执行（如「工具 → 数据质量评分」）。

**完成记录（2026-12-03）：** 已实施，`ctest` 48/48 通过（新增 `tst_featurecatalog`）。

- 新增 `src/app/ui/actionregistry.h`、`tests/tst_featurecatalog.cpp`
  （计划外补充：直接覆盖追加/去重/非法 menuPath/冻结四类行为）。
- `FeatureSpec` 含 `QKeySequence`，构造时会访问平台集成层：`tst_featurecatalog`
  必须用 `QTEST_MAIN` + `-platform offscreen`，用 `QTEST_APPLESS_MAIN` 会在
  `QKeySequence::QKeySequence` 处访问违例（0xC0000005）。这是实施时踩到的坑。
- 与计划的两处偏离（排序、内置处理器归属）已回写设计文档 §7.2 / §7.3 与本文件。

**回滚点：** 若菜单项缺失，检查 `all()` 是否被提前调用过（静态初始化顺序），
以及在 `registerFeature` 里误用了 `const_cast` 后未同步 size。

---

### Task 3: `osm_core` 改 SHARED + 显式导出

**Files:**
- Create: `src/core/osmcore_export.h`
- Modify: `src/core/CMakeLists.txt`（第 13 行 `STATIC` → `SHARED`）
- Modify: 导出类的头文件（见 Step 3 清单）
- Modify: 顶层 `CMakeLists.txt`（install 列表、core DLL 部署）
- Modify: `tests/CMakeLists.txt`（PATH 或拷贝 DLL）

**Interfaces:**
- Produces: `OSM_CORE_EXPORT` 宏；`osm_core.dll` + 导入库 `osm_core.lib`

- [x] **Step 1: 导出宏**

`src/core/osmcore_export.h`：

```cpp
#pragma once
#if defined(_WIN32)
#  ifdef OSM_CORE_LIBRARY
#    define OSM_CORE_EXPORT __declspec(dllexport)
#  else
#    define OSM_CORE_EXPORT __declspec(dllimport)
#  endif
#else
#  define OSM_CORE_EXPORT __attribute__((visibility("default")))
#endif
```

- [x] **Step 2: CMake**

```cmake
add_library(osm_core SHARED ${OSM_CORE_SOURCES})   # 现有 add_library 列表保持不动
target_compile_definitions(osm_core PRIVATE OSM_CORE_LIBRARY)
```

其余 `target_sources` / `target_link_libraries` 分支不动。

- [x] **Step 3: 加导出宏（第一批）**

给以下类的声明加 `OSM_CORE_EXPORT`（并 `#include "osmcore_export.h"`）：

| 文件 | 类 |
|------|-----|
| `io/provider/DataProvider.h` | `DataProvider`（QObject） |
| `io/provider/DataProviderCatalog.h` | `DataProviderCatalog` |
| `io/provider/DataProviderRegistry.h` | `DataProviderRegistry` |
| `io/provider/DataSourceURI.h` | `DataSourceURI` |
| `io/provider/FeatureIterator.h` | `FeatureIterator`、`FeatureIteratorBackend` |

第二批（等插件真要用时再加，避免一次改太多）：
`MemoryDataProvider`、`PostgresDataProvider`、`SqliteDataProvider`、`Feature`、
`Fields`、`Geometry`、`CoordinateReferenceSystem`。

**不要用 `WINDOWS_EXPORT_ALL_SYMBOLS`。** 它只导出函数符号，QObject 子类的
`staticMetaObject` 与 vtable 是数据符号，漏掉的表现是一堆 `qt_meta_*` 未解析。

- [x] **Step 4: 部署与测试**

顶层 `CMakeLists.txt`：
- `install(TARGETS ...)` 增加 `osm_core`；
- 在 `osm_deploy_runtime_dlls()` 里追加一条把 `$<TARGET_FILE:osm_core>` 拷到
  `$<TARGET_FILE_DIR:${target}>`。

`tests/CMakeLists.txt`：把 `$<TARGET_FILE_DIR:osm_core>` 加到已有 `_osm_path`
的最前面（第 349 行那组 `string(APPEND ...)` 之前）。

- [x] **Step 5: 验证**

```bash
cmake --preset ninja-debug && cmake --build --preset ninja-debug
ctest --preset ninja-debug --output-on-failure
dumpbin /exports build/ninja-debug/osm_core.dll | grep -c "DataProvider"
```

GUI 手测：双击 exe 能启动（不再依赖静态链接进 exe 的 core 代码）；
`osm_cli --stats data/sample/sample.osm` 正常。

**回滚点：** 这一步最容易出问题。若链接错误集中在某几个类，说明漏了导出宏；
若运行时 `0xC0000135`，说明 DLL 没拷到 exe 同目录。

**完成记录（2026-12-03）：** 已实施，`ctest` 48/48 通过。

- **导出策略改为混合**（偏离初版"全显式"）：自由函数交给
  `WINDOWS_EXPORT_ALL_SYMBOLS` 生成 .def（实测导出 8015 个符号），类的静态数据
  用 `OSM_CORE_EXPORT` 显式标注。首批标注 `src/core/io/provider/` 下 9 个类。
- 新增 `src/core/osmcore_export.h`；`install(TARGETS)` 加入 `osm_core`；
  `tests/CMakeLists.txt` 的 `PATH` 前置 `$<TARGET_FILE_DIR:osm_core>`。
- 无需 POST_BUILD 拷贝：Ninja 与 VS 多配置都把 DLL 与 exe 放在同一产物目录。
- 验证：`osm_cli data/sample/sample.osm --stats` 正常（证明 DLL 加载与 core 代码可执行）；
  全部测试通过；`-platform offscreen` 启动 GUI 存活 5 秒无崩溃。
- **未验证项**：真实窗口启动。当前沙箱禁止创建窗口（连 `notepad.exe` 都返回
  "拒绝访问"），`osm_workbench.exe` 在真实平台下被 bash 报 SIGSEGV，离屏平台正常。
  需要用户在桌面双击确认——这是环境限制，不是已知代码缺陷。

---

### Task 4: 插件 ABI 头（`core::plugin`）

**Files:**
- Create: `src/core/plugin/buildkey.h`、`buildkey.cpp`
- Create: `src/core/plugin/pluginmetadata.h`
- Create: `src/core/plugin/host.h`
- Create: `src/core/plugin/iplugin.h`
- Modify: `src/core/CMakeLists.txt`（加 `plugin/buildkey.cpp`）
- Modify: 顶层 `CMakeLists.txt`（`OSM_WB_VERSION_NUMBER` 编译定义）
- Create: `tests/tst_pluginabi.cpp`（BuildKey 比较与 IID 声明可编译）

**Interfaces:**
- Produces: 设计文档第 8 节列出的全部类型

- [x] **Step 1: BuildKey**

`buildkey.h` 按设计文档 8 节；`buildkey.cpp`：

```cpp
BuildKey BuildKey::current()
{
    BuildKey key;
#if defined(_MSC_VER)
    key.msvcVersion = _MSC_VER;
#endif
#if defined(QT_DEBUG) || defined(_DEBUG)
    key.debugBuild = true;
#endif
    return key;
}
```

`projectVersion` 由 `OSM_WB_VERSION_NUMBER` 宏注入（顶层 CMake：
`math(EXPR ...)` 拼 `major*10000 + minor*100 + patch`，与 `project(... VERSION 0.1)` 对应）。
`toString()` 输出人能读的一行，供日志与 `--list-plugins` 使用。

- [x] **Step 2: Host / IPlugin**

严格按设计文档 8 节的代码。`Host::registerFeature` 的 handler 类型是
`std::function<void()>`——**不要**加 `QWidget*` 参数，那会把 QtWidgets 拖进 core。

- [x] **Step 3: 单元测试**

`tests/tst_pluginabi.cpp`：
- `BuildKey::current() == BuildKey::current()`；
- 改一个字段后 `!=`；
- `toString()` 非空且包含 "Qt"；
- 一个空的 `IPlugin` 实现能编译（验证接口无 QtGui 依赖）。

`target_link_libraries(tst_pluginabi PRIVATE osm_core Qt6::Test)`。

- [x] **Step 4: 验证**

```bash
ctest --preset ninja-debug -R tst_pluginabi --output-on-failure
grep -rn "QtGui\|QtWidgets\|QWidget" src/core/plugin/   # 应为空
```

**完成记录（2026-12-03）：** 已实施，`ctest` 49/49 通过。

- 新增 `src/core/plugin/{buildkey.h,buildkey.cpp,pluginmetadata.h,host.h,iplugin.h}`
  与 `tests/tst_pluginabi.cpp`（5 条用例）。
- **踩坑**：`OSM_WB_VERSION_NUMBER` 只在顶层算了数，忘了 `target_compile_definitions`，
  导致 `BuildKey::current().projectVersion == 0`——ABI 校验会永远失败且不报错。
  已改为 `target_compile_definitions(osm_core PUBLIC OSM_WB_VERSION_NUMBER=...)`，
  并由 `tst_pluginabi` 的 `projectVersionInjected` 守门（0 即失败）。
- 同名坑：**PUBLIC** 而不是 PRIVATE —— 插件也要拿到同一个值。
- `iplugin.h` 的 IID 固定为 `org.osmworkbench.core.IPlugin/1`，测试里断言了这个字符串。

---

### Task 5: PluginManager + 宿主实现 + 接线

**Files:**
- Create: `src/app/plugin/apppluginhost.h`、`apppluginhost.cpp`
- Create: `src/app/plugin/pluginmanager.h`、`pluginmanager.cpp`
- Modify: `src/app/CMakeLists.txt`（登记新 cpp）
- Modify: `src/app/main.cpp`（加载插件 + freeze）
- **不修改** `src/cli/*`：CLI 不加载插件（设计文档 7.9），`osm_cli` 只链 `Qt6::Core`。

**Interfaces:**
- Consumes: `core::plugin::Host`、`core::plugin::IPlugin`、`FeatureCatalog::registerFeature`、
  `ActionRegistry`、`AppController::providerRegistry()`
- Produces: `app::PluginManager::instance()`、`loadAll(dir, host)`、`entries()`

- [x] **Step 1: AppPluginHost**

```cpp
class AppPluginHost : public core::plugin::Host
{
public:
    AppPluginHost(core::DataProviderRegistry *providers, QObject *logSink);
    core::DataProviderRegistry &providers() override;
    bool registerFeature(const core::plugin::FeatureContribution &spec,
                         std::function<void()> handler, QString *error) override;
    void log(const QString &message) override;
    void warn(const QString &message) override;
    core::plugin::BuildKey buildKey() const override;
};
```

`registerFeature` 做四件事：`QKeySequence(spec.shortcut)` 转换 → 构造
`app::FeatureSpec`（`status = Implemented`、`job = FeatureJob::None`）→
`FeatureCatalog::registerFeature` → 成功后 `ActionRegistry::instance().registerHandler(id, handler)`。
任一失败写 `error` 并返回 false。

日志：v1 先 `qInfo/qWarning` + 一个 `QStringList m_messages`，Task 7 再接事件日志面板。

- [x] **Step 2: PluginManager**

```cpp
int loadAll(const QString &directory, core::plugin::Host *host);
QStringList searchPaths() const;   // {exe/plugins} + OSM_WB_PLUGIN_PATH（分号分隔）
```

实现要点：
- `QDir(directory).entryInfoList({"*.dll"}, QDir::Files, QDir::Name)` —— 名字排序，
  保证加载顺序稳定可复现；
- 每个文件 `QPluginLoader loader(path)`；`loader.instance()` 为空则读 `loader.errorString()`
  记为 `LoadFailed`；
- `qobject_cast<core::plugin::IPlugin *>(obj)` 失败 → `NotAPlugin`；
- `metadata().buildKey != host->buildKey()` → `AbiMismatch`（两个 key 都记进 message）；
- `initialize()` 用 `try/catch (...)` 包住 → `InitFailed`；
- **`loader` 对象存进成员容器**（`QVector<std::unique_ptr<QPluginLoader>>`），
  不能是局部变量——局部析构会导致 DLL 卸载，插件注册的 `std::function` 立即悬垂；
- 已加载过的路径用 `QSet<QString>` 去重，允许重复调用 `loadAll`。

- [x] **Step 3: main.cpp 接线（顺序不能错）**

```cpp
AppController controller;
AppPluginHost host(&controller.providerRegistry(), nullptr);
for (const QString &dir : app::PluginManager::instance().searchPaths())
    app::PluginManager::instance().loadAll(dir, &host);
app::FeatureCatalog::freeze();          // 之后 all() 不再变化
app::MainWindow window(&controller);
```

**顺序理由**：`MainWindow::buildActions()` 读 `FeatureCatalog::all()` 建 `QAction`，
插件项必须在它之前进表；`freeze()` 保证 `find()` 返回的指针在窗口生命周期内有效。

- [x] **Step 4: 插件信息对话框（替代原 CLI `--list-plugins`）**

新增 `src/app/ui/dialogs/plugininfodialog.{h,cpp}`：QTableWidget 展示
`PluginManager::entries()` 的五列（文件名 / id / 版本 / 状态 / 原因），
状态用颜色区分（Loaded 正常，其余灰色/警告色）。
入口挂在「帮助 → 插件信息」，在 `MainWindow::buildMenus()` 的 help 分组里加一条，
并在 `registerHandlers()` 里注册处理器。

**为什么不放 CLI**：CLI 不加载插件（设计文档 7.9）。把 `PluginManager` 编进
`osm_cli` 会让它从"只依赖 Qt6::Core 的薄前端"变成半个 GUI 宿主，而 v1 插件
贡献的 Provider 与菜单命令 CLI 一个都用不上。诊断信息给 GUI 用户看就够了。

- [x] **Step 5: 验证**

```bash
cmake --build --preset ninja-debug
ctest --preset ninja-debug --output-on-failure
grep -rn "DataProviderRegistry::instance" src/       # 只剩定义处
grep -rn "Qt6::Widgets\|app/plugin" src/cli/         # 应为空
```

GUI 手测：无插件目录时正常启动；「帮助 → 插件信息」显示"未发现插件"。

**完成记录（2026-12-03）：** 已实施，`ctest` 49/49 通过。

- 新增 `src/app/plugin/{pluginmanager,apppluginhost}.{h,cpp}`、
  `src/app/ui/dialogs/plugininfodialog.{h,cpp}`；
  `FeatureCatalog` 增加 `help.plugins` 条目，帮助菜单与处理器同步登记。
- `main.cpp` 接线顺序：`AppController`（注册内置 Provider）→ `AppPluginHost`
  → `PluginManager::loadAll()` → `FeatureCatalog::freeze()` → `MainWindow`。
- 踩坑两处：
  1. `QVector<std::unique_ptr<...>>` 编译不过（QVector 要求可拷贝），保活的
     loader 容器改用 `std::vector`。
  2. `QVBoxLayout` 的头是 `<QtWidgets/qboxlayout.h>`，不存在 `qvboxlayout.h`。
- 运行期验证（真插件加载）留给 Task 6 的 `tst_pluginhost`；本步只保证
  无插件时启动不受影响。

---

### Task 6: 示例插件 + 端到端测试

**Files:**
- 外部工程（**不入本仓库**）：`<插件工程>/CMakeLists.txt`、
  `<插件工程>/example/{CMakeLists.txt,exampleplugin.cpp}`
- Create: `tests/tst_pluginhost.cpp`
- Modify: `tests/CMakeLists.txt`（登记 `tst_pluginhost`，编译 app 侧 `pluginmanager.cpp`）

> **实施变更（2026-12-03）**：按用户要求，插件源码移出主仓库，放在独立工程里
> （本机 `D://osm_workbench_plugins`）。主仓库不再有 `plugins/` 目录，
> 顶层 CMake 也不加 `OSM_WB_BUILD_PLUGINS` 开关。端到端测试改为读环境变量
> `OSM_WB_TEST_PLUGIN_DIR`，未设置时 QSKIP。

**Interfaces:**
- Consumes: `core::plugin::IPlugin`、`Host`、`DataProvider`（导出后的）
- Produces: `plugins/example/osm_plugin_example.dll`；`tst_pluginhost` 测试目标

- [x] **Step 1: 示例插件**

一个类同时做两件事，用来证明两条注册路径都通：
- `initialize()` 里 `host->providers().registerProvider("demo", ...)`，返回一个
  极简的 `DataProvider` 子类（或复用 `MemoryDataProvider` 若已导出）；
- `host->registerFeature({"demo.count", "示例：统计标签数", "插件/示例", "Ctrl+Shift+K", ...}, handler)`，
  handler 弹一个 `QMessageBox` 显示"插件已运行"。

`CMakeLists.txt`：

```cmake
add_library(osm_plugin_example MODULE exampleplugin.cpp)
target_link_libraries(osm_plugin_example PRIVATE osm_core Qt6::Widgets)
target_include_directories(osm_plugin_example PRIVATE ${CMAKE_SOURCE_DIR}/src)
set_target_properties(osm_plugin_example PROPERTIES PREFIX ""
    LIBRARY_OUTPUT_DIRECTORY "$<TARGET_FILE_DIR:osm_workbench>/plugins")
```

- [x] **Step 2: 端到端用例（Qt Test，不走 CLI）**

`tests/tst_pluginhost.cpp` 直接构造宿主并加载示例插件，绕开 CLI：

```cpp
class StubHost : public core::plugin::Host { /* providers / log / buildKey 最小实现 */ };

void loadExample()
{
    core::DataProviderRegistry registry;          // 空表，不调 instance()
    registry.registerBuiltinProviders();
    StubHost host(&registry);
    const int loaded = app::PluginManager::instance()
        .loadAll(QStringLiteral(PLUGIN_OUTPUT_DIR), &host);

    QCOMPARE(loaded, 1);
    QVERIFY(registry.contains(QStringLiteral("demo")));
    QVERIFY(registry.createProvider(QStringLiteral("demo:"), nullptr) != nullptr);  // 关键断言
    QVERIFY(app::FeatureCatalog::find(QStringLiteral("demo.count")) != nullptr);
    QVERIFY(app::ActionRegistry::instance().hasHandler(QStringLiteral("demo.count")));
}
```

`PLUGIN_OUTPUT_DIR` 用 `target_compile_definitions` 注入，指向 `plugins/example`
的输出目录。`add_dependencies(tst_pluginhost osm_plugin_example)` 保证构建顺序。

**这条断言就是原来 `--probe-provider` 的作用**：`createProvider("demo:")` 成功，
证明插件注册真的进了宿主的表，而不是写进自己那份副本。

- [x] **Step 3: ABI 拒绝用例**

同一个测试文件里，构造一个 `buildKey().debugBuild` 取反的 `StubHost`，
再调一次 `loadAll`（用新的 `PluginManager` 实例，避免去重），断言：
加载数为 0、`entries()` 最后一条状态为 `AbiMismatch`、`registry` 里没有 `demo`。
主程序不崩、不抛异常即为通过。

- [x] **Step 4: 验证**

```bash
cmake --preset ninja-debug && cmake --build --preset ninja-debug
ctest --preset ninja-debug -R tst_pluginhost --output-on-failure
scripts\run.bat            # 手测：工具 → 插件 → 示例
```

**不做 CLI 冒烟的原因**：CLI 不加载插件，任何 `osm_cli --list-plugins` 之类
的用例都验证不到插件层。`tst_pluginhost` 反而更准——它限定了"插件注册 →
宿主注册表可见"这条链路，不受 GUI 与命令行参数干扰。

**完成记录（2026-12-03）：** 已实施，`ctest` **50/50 通过**（含真实加载）。

- 外部插件工程：`D://osm_workbench_plugins`，根 `CMakeLists.txt` 用导入目标
  `osm_core`（`IMPORTED_IMPLIB` 指向 `<构建目录>/src/core/osm_core.lib`），
  通过 `OSM_WB_SOURCE_DIR` / `OSM_WB_BUILD_DIR` / `OSM_WB_VERSION_NUMBER`
  三个缓存变量对接主程序；产物默认落到 `<构建目录>/plugins`。
- 插件做了两件事：注册 `demo:` 数据源（复用 `MemoryDataProvider`）+ 注册
  「工具 → 插件 → 示例插件」命令。
- 实测结果（`tst_pluginhost` 直跑）：
  ```
  QINFO : 插件已加载: 示例插件 v1.0.0
  PASS  : loadsPluginAndRegistersProvider()      ← createProvider("demo:") 成功
  QWARN : 插件 ABI 不匹配，已跳过: ... 插件以 .../Release/工程 100 构建，主程序为 .../Debug/工程 100
  PASS  : rejectsAbiMismatch()
  ```
- 踩坑：
  1. `CoordinateReferenceSystem` 的 `QString` 构造是 private，插件要用
     `fromAuthId("EPSG:4326")`。
  2. 独立工程配置时 CMake 找不到 `rc.exe`（沙箱里 `env.bat` 探测 SDK 用的
     `reg.exe` 被拦），解决办法是用 `-C local-cache.cmake` 把
     `CMAKE_RC_COMPILER` / `CMAKE_MT` 写进初始缓存。
  3. 插件工程里 `RUNTIME_OUTPUT_DIRECTORY` 必须设，只设 LIBRARY 在 Windows 不生效。

---

### Task 7: 收口（文档、日志面板、部署）

**Files:**
- Modify: `README.md`（新增「插件」一节：目录约定、BuildKey、示例、限制）
- Modify: `src/app/ui/docks/eventlogdock.cpp`（启动汇总一条）
- Modify: 顶层 `CMakeLists.txt`（install 插件目录）
- Modify: `.gitignore`（`plugins/*/build`、`*.pdb` 若需要）

- [ ] **Step 1: 事件日志汇总**
启动后写一条：`已加载 N 个插件，M 个被跳过（详见「帮助 → 插件信息」）`。
失败项用 `EventKind::Warning`。

- [ ] **Step 2: README**
写清四件事：插件放哪、BuildKey 由什么组成、v1 不支持什么（热卸载 / 自定义面板 /
访问当前数据）、**CLI 不加载插件**（以及为什么：插件贡献的 Provider 与菜单命令
CLI 都用不上，接口仍在 core 所以将来能加）。

- [ ] **Step 3: 全量验证**

```bash
scripts\build.bat
scripts\test.bat
grep -rn "DataProviderRegistry::instance" src/     # 只剩定义处
grep -rn "QtGui\|QtWidgets" src/core/plugin/       # 应为空
```

---

## 任务依赖

```
Task 1 (去单例) ──┐
                  ├─→ Task 4 (ABI 头) ─→ Task 5 (Manager+接线) ─→ Task 6 (示例+e2e) ─→ Task 7
Task 2 (目录/处理器) ┘
Task 3 (SHARED+导出) ─────────────────────┘
```

Task 1、2、3 之间无依赖，可并行；但 3 的编译错误会掩盖 1、2 的问题，
建议串行做、每个 Task 单独提交。
