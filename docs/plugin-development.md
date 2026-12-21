# OSM Workbench 插件开发指南

## MCP 接入

插件通过 `Host::registerFeature` 注册的每个可用命令，会在工作台启动并成功加载插件后自动成为无参数 MCP 工具。客户端刷新 `tools/list` 即可。调用沿用原插件处理器，返回 `command` 和 `dispatched`。如果命令打开对话框，仍需完成插件自己的交互。仅注册数据源不会自动生成操作命令。

例如 `test.counter.increment` 对应 `test_counter_increment`。冲突、超长或包含非法字符的名称会获得带摘要的备用名，以工具列表为准。禁用插件、标记待移除或移除命令处理器后，宿主会在调用时重新核验权限。

需要无界面传入参数并返回结果时，插件可额外继承 [McpToolsV1](../src/core/plugin/mcptools.h)。在 `mcpTools()` 中声明局部名称、标题、描述、输入和输出字段，在 `callMcp()` 中调用插件现有的业务逻辑。返回空字符串表示成功，非空字符串为错误。工具 ID 由插件 ID 和局部名称组成。所有声明字段必填，支持 string、integer、number、boolean 及带 items 的数组和带 properties 的对象。避免在输出中包含凭据。示例见 [mcp_fixture.cpp](../tests/mcp_fixture.cpp)。

在「设置 → MCP 服务…」开启后，已认证客户端默认直接执行插件工具。需要审批时启用「非只读操作逐次确认」。操作前应在插件中校验业务参数和目标状态。

本文面向要为本程序写扩展的开发者。读完后你应该能：从零建一个独立工程、编出一个插件 DLL、
在主程序里看到并运行自己的命令，或者接入一个新的数据源。

插件机制的设计取舍见 [插件系统设计](design/plugin-system.md)。本文只讲**怎么做**。

---

## 1. 插件能做什么

| 能力 | 入口 | 说明 |
|------|------|------|
| 注册命令 | `Host::registerFeature()` | 出现在「插件」菜单、插件工具栏、工具箱里，可带快捷键 |
| 注册数据源 | `Host::providers().registerProvider()` | 新的 URI scheme，主程序的数据源面板能用它读表 |
| 列出已打开图层 | `Host::layers()` | 返回 id / 名称 / 文件路径 / 来源说明，插件据此做输入选择 |
| 把结果加入画布 | `Host::addLayerFromProvider()` | 插件把自己的一层数据包成只读 `DataProvider`，宿主导入成派生图层并缩放显示 |
| 写日志 | `Host::log()` / `Host::warn()` | 带 `[plugin]` 前缀输出，管理器里也看得到 |

**不能做**（v1 的边界，不是没实现）：

- **不能热卸载/热重载**。Qt 无法安全卸载正在被调用的 DLL，所以启用、禁用、卸载都**重启后生效**。
- **不能往界面里塞自定义面板**。插件只能贡献命令（点了执行你的代码）、数据源与图层，不能加 Dock。
- **不能修改内置功能的行为**。只能新增，不能替换。
- **不能改图层内容**。`Host::layers()` 只给描述，插件拿不到宿主图层对象；要处理某个图层，按它给的路径自己再读一遍。

如果你需要"电池式的复杂界面"，正确做法是命令里弹自己的 `QDialog`/`QMainWindow`。

---

## 2. 三十秒版本

一个能跑的最小插件就三个函数：

```cpp
#include "plugin/host.h"
#include "plugin/iplugin.h"
#include <QtWidgets/qmessagebox.h>

class HelloPlugin : public QObject, public core::plugin::IPlugin
{
    Q_OBJECT
    Q_PLUGIN_METADATA(IID "org.osmworkbench.core.IPlugin/1")
    Q_INTERFACES(core::plugin::IPlugin)

public:
    core::plugin::PluginMetadata metadata() const override
    {
        core::plugin::PluginMetadata m;
        m.id = QStringLiteral("org.example.hello");   // 全局唯一
        m.name = tr("你好插件");
        m.version = QStringLiteral("1.0.0");
        m.vendor = QStringLiteral("你的名字");
        m.description = tr("演示用插件");
        m.buildKey = core::plugin::BuildKey::current();   // 必须，见第 6 节
        return m;
    }

    bool initialize(core::plugin::Host *host, QString *error) override
    {
        core::plugin::FeatureContribution spec;
        spec.id = QStringLiteral("org.example.hello.greet");
        spec.title = tr("打个招呼");
        spec.menuPath = QStringLiteral("插件/你好插件");
        spec.summary = tr("弹出提示框");
        spec.iconKey = QStringLiteral("sparkle");
        spec.toolbarText = tr("问候");
        return host->registerFeature(spec, [] {
            QMessageBox::information(nullptr, QObject::tr("你好"), QObject::tr("插件跑起来了"));
        }, error);
    }

    void shutdown() override {}
};

#include "helloplugin.moc"
```

把目标编成 `helloplugin.dll`，放进 `plugins/`，重启程序，菜单里就有了。

---

## 3. 环境要求（最容易被忽略的一步）

插件必须与主程序 **ABI 完全一致**，否则会被拒绝加载（这是保护，不是故障）：

| 字段 | 来自 | 典型值 | 不一致的后果 |
|------|------|--------|--------------|
| `qtVersion` | `QT_VERSION` | 6.10.1 | QPluginLoader 直接拒绝 |
| `msvcVersion` | `_MSC_VER` | 1944 | 加载后随机崩溃 |
| `debugBuild` | `QT_DEBUG` / `_DEBUG` | Release | **Debug/Release 混用必崩内存** |
| `projectVersion` | `OSM_WB_VERSION_NUMBER` | 100（0.1.0） | 拒绝加载 |

所以你的编译环境必须与主程序相同：

- 同一套 Qt（`D:/qt/6.10.1/msvc2022_64`）
- 同一个 MSVC 工具集（VS2022 14.44）
- 同样的 `CMAKE_BUILD_TYPE`（主程序发布版是 Release）
- 同样的运行库（`/MD`，不要手改 `/MT`）

> 为什么不用 `qt_add_plugin` 自动带这些？因为它只校验 Qt 版本和 IID，不校验编译器与运行库。
> Debug 主程序加载 Release 插件不会当场报错，而是在某次 `std::string` 析构时崩掉，
> 那种问题查起来要命。所以我们自己比。

---

## 4. 建工程

插件源码**不要**放在主仓库里（主仓库 `plugins/` 目录不存在）。单独建一个目录，例如
`D:\osm_workbench_plugins`，结构：

```
osm_workbench_plugins/
├── CMakeLists.txt
├── local-cache.cmake        # 本机 Qt / Windows SDK 路径
└── hello/
    ├── CMakeLists.txt
    └── helloplugin.cpp
```

### 4.1 根 CMakeLists.txt

```cmake
cmake_minimum_required(VERSION 3.25)
project(osm_workbench_plugins LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)          # Q_OBJECT 与 Q_PLUGIN_METADATA 都需要

# ---- 与主程序的三个对接点 ----
set(OSM_WB_SOURCE_DIR "D:/qt_application/osm_workbench" CACHE PATH
    "主程序源码目录（提供 src/core 头文件）")
set(OSM_WB_BUILD_DIR "D:/qt_application/osm_workbench/build/ninja-release" CACHE PATH
    "主程序构建目录（含 src/core/osm_core.lib）")
set(OSM_WB_VERSION_NUMBER "100" CACHE STRING
    "必须与主程序的 OSM_WB_VERSION_NUMBER 一致，否则被 ABI 校验拒绝")
set(OSM_WB_PLUGIN_OUTPUT_DIR "${OSM_WB_BUILD_DIR}/plugins" CACHE PATH
    "插件 DLL 输出目录")

if(NOT EXISTS "${OSM_WB_BUILD_DIR}/src/core/osm_core.lib")
    message(FATAL_ERROR "找不到 osm_core.lib，先构建主程序：scripts\\build.bat release")
endif()

find_package(Qt6 6.5 REQUIRED COMPONENTS Core Widgets Sql)

# osm_core 是共享库：用导入目标，不要重复编 core 的源码
add_library(osm_core SHARED IMPORTED)
set_target_properties(osm_core PROPERTIES
    IMPORTED_IMPLIB "${OSM_WB_BUILD_DIR}/src/core/osm_core.lib"
    IMPORTED_LOCATION "${OSM_WB_BUILD_DIR}/osm_core.dll"
    INTERFACE_INCLUDE_DIRECTORIES "${OSM_WB_SOURCE_DIR}/src/core"
    INTERFACE_COMPILE_DEFINITIONS "OSM_WB_VERSION_NUMBER=${OSM_WB_VERSION_NUMBER}")

add_subdirectory(hello)
```

`INTERFACE_COMPILE_DEFINITIONS` 这一行不能省——漏了 `projectVersion` 会是 0，
插件永远被判定 ABI 不匹配，而且日志里只写"工程 0"。

### 4.2 单个插件的 CMakeLists.txt

```cmake
add_library(osm_plugin_hello MODULE helloplugin.cpp)
target_link_libraries(osm_plugin_hello PRIVATE osm_core Qt6::Core Qt6::Widgets)
set_target_properties(osm_plugin_hello PROPERTIES
    PREFIX ""
    LIBRARY_OUTPUT_DIRECTORY "${OSM_WB_PLUGIN_OUTPUT_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${OSM_WB_PLUGIN_OUTPUT_DIR}")
```

- `MODULE` 而不是 `SHARED`：插件不被任何目标链接，也不需要导入库。
- Windows 上 `.dll` 是**运行时**产物，只设 `LIBRARY_OUTPUT_DIRECTORY` 不生效，必须同时设 `RUNTIME_OUTPUT_DIRECTORY`。
- 只用 `Qt6::Core` 的插件可以不链 Widgets；一旦 `#include <QtWidgets/...>` 就必须链。

### 4.3 local-cache.cmake

命令行传带空格的路径很容易被 cmd 转义吃掉，写成初始缓存文件最省事：

```cmake
set(CMAKE_PREFIX_PATH "D:/qt/6.10.1/msvc2022_64" CACHE PATH "")
set(CMAKE_RC_COMPILER "C:/Program Files (x86)/Windows Kits/10/bin/10.0.26100.0/x64/rc.exe" CACHE FILEPATH "")
set(CMAKE_MT         "C:/Program Files (x86)/Windows Kits/10/bin/10.0.26100.0/x64/mt.exe" CACHE FILEPATH "")
```

SDK 版本按本机实际改（`C:\Program Files (x86)\Windows Kits\10\bin\` 下看得到）。

### 4.4 构建

在**已配置 MSVC 环境**的终端里（主仓库的 `scripts\env.bat` 就是干这个的）：

```bat
call D:\qt_application\osm_workbench\scripts\env.bat
cmake -S D:\osm_workbench_plugins -B D:\osm_workbench_plugins\build ^
      -G Ninja -DCMAKE_BUILD_TYPE=Release -C D:\osm_workbench_plugins\local-cache.cmake
cmake --build D:\osm_workbench_plugins\build
```

产物会直接落到主程序的 `<构建目录>/plugins/`，启动程序即可看到。

---

## 5. 插件类的两条硬规矩

### 5.1 IID 必须逐字一致

```cpp
Q_PLUGIN_METADATA(IID "org.osmworkbench.core.IPlugin/1")
Q_INTERFACES(core::plugin::IPlugin)
```

字符串写错一个字符，`qobject_cast` 就返回空，程序只会说"不是插件"，不会说哪错了。
以后接口语义变了，IID 尾号会递增（`/2`），旧插件会被明确判定"不是本程序的插件"。

### 5.2 三个函数各自什么时候被调

```
程序启动
  └─ 删掉上次标记卸载的文件
  └─ 读用户禁用列表
  └─ QPluginLoader::instance()      ← DLL 在这被加载（依赖缺失会在这里失败）
  └─ metadata()                     ← 读身份信息；此时还没有任何注册动作
  └─ 比 BuildKey（不一致就跳过）
  └─ initialize(host, &error)       ← 你注册命令/数据源；必须快
  └─ 冻结功能目录
  └─ 构造主窗口（此时才会用到你注册的命令）
...
程序退出
  └─ shutdown()                     ← 进程正在拆，别做耗时或依赖其它插件的事
```

`initialize()` 里**不要**做耗时操作（网络、扫大文件）。启动是同步的，慢一步整个程序就慢。
真要预热，起自己的 `QThread` 或 `QtConcurrent`，但**注册类调用必须回到主线程**。

失败处理：`initialize()` 返回 `false` 只会让这个插件不可用，不影响其它插件和主程序启动。
所以尽量把"能注册几样算几样"的错误就地 `host->warn()` 记录，而不是整体失败。

---

## 6. 注册命令

```cpp
core::plugin::FeatureContribution spec;
spec.id      = QStringLiteral("org.example.stats.count");  // 全局唯一
spec.title   = tr("统计标签数量");                            // 菜单文字（写完整）
spec.menuPath= QStringLiteral("插件/示例插件");                // 第一段固定「插件」，后面是子菜单
spec.shortcut= QStringLiteral("Ctrl+Shift+K");               // 可空
spec.summary = tr("状态栏提示与工具提示");
spec.iconKey = QStringLiteral("sparkle");                    // 可空
spec.toolbarText = tr("统计");                                // 工具栏短标签，空则用 title
spec.inToolbar    = true;                                     // false = 只进菜单和工具箱
spec.order   = 100;                                           // 同一子菜单内排序

host->registerFeature(spec, [] { /* 在主线程执行 */ }, &error);
```

要点：

- **id 用反向域名**，避免与内置功能（`file.open`、`job2.clean.auto`）或别的插件撞车。撞了会注册失败。
- **`menuPath` 必须有 `/`**。写成 `"插件"` 这种单段会被拒绝——菜单结构靠第二段决定子菜单名。
- 一个插件的多条命令用同一个子菜单名，就会自动归到一个子菜单里。
- **handler 在 GUI 主线程被调用**，可以直接弹对话框、改界面；耗时任务自己扔到工作线程。
- 同一个 `QAction` 同时用于菜单与工具栏，`toolbarText` 通过 `setIconText()` 生效。

### 6.1 可用的图标 key

`iconKey` 取自内置矢量图标集（`src/app/ui/icons.cpp`）：
`toolbox` `search` `sparkle` `check` `new` `open` `close` `export` `save` `parse` `cancel`
`theme` `zoom-in` `zoom-out` `zoom-fit` `reset-layout` `fullscreen` `node` `road` `area`
`pan` `select` `about` `plugin` `help` `roadmap` `keyboard` `gear` `browser-*`（表格、字段等）。

留空不是错误，只是没有图标。想用自己的图，在 handler 里自己画窗口即可——目前不支持给
FeatureContribution 指定图片文件（那是下一步的事）。

---

## 7. 注册数据源

```cpp
const bool ok = host->providers().registerProvider(
    QStringLiteral("demo"),                      // scheme，小写
    [](const core::DataSourceURI &uri, QString *error) -> std::unique_ptr<core::DataProvider> {
        // 在这里解析 uri.param("...")，打开文件/连接
        // 失败就写 *error 并返回 nullptr —— 主程序会把原因显示给用户
        return std::make_unique<MyProvider>(uri, error);
    });
```

注册后，`demo:` 就和内置的 `sqlite:`、`postgresql:` 平起平坐：主程序数据源面板、图层导入、
导出流程都会走你的工厂。

### 7.3 把结果放进画布

```cpp
// 1) 插件自己造一个只读 Provider（内存、文件、网络都行）
auto provider = std::make_unique<MyProvider>(uri, &error);
if (!provider->isValid()) { /* 报错 */ }

// 2) 交给宿主：它同步读完全部要素、建显示索引、作为「派生图层」加入工作区并缩放过去
const bool ok = host->addLayerFromProvider(std::move(provider), tr("分析结果"), &error);
```

约束：

- 调用发生在 GUI 主线程，Provider 也在主线程创建；**不要**把它挪到别的线程后再交。
- 宿主会按图层 CRS 判断能否显示（只认 EPSG:4326/4490 与 3857/900913），其余明确拒绝并回错误。
- 图层是派生的：不写进 `.osmwp`，工程重开后需要重新生成。
- 加入后宿主会发 `layersChanged` 并缩放到该图层，插件不用自己找窗口。

### 7.4 拿到"用户现在打开了什么"

```cpp
for (const auto &layer : host->layers()) {
    // layer.id / name / path / source / featureCount / isFile
}
```

`isFile` 为真表示有本地文件、插件可以按 `path` 自己读；数据库或派生图层没有文件路径，
插件无法直接读取（这是能力边界，不是遗漏）。`layers()` 是快照：调用时刻的清单，
不要缓存到下次命令。

### 7.1 工厂在哪个线程跑

**不保证在主线程**。主程序读表是在 worker 线程里调用 `createProvider()` 的。
所以：

- 工厂函数本身必须线程安全（别改全局状态）；
- 你的 `DataProvider` 实例只在创建它的线程里被使用；
- 不要在工厂里碰界面。

### 7.2 实现 DataProvider

`DataProvider` 在 `src/core/io/provider/DataProvider.h`，纯虚函数一共这些：

```cpp
QString name() const;                       // providerKey
QString description() const;                // 中文说明
bool isValid() const;                       // 打开成功且未 close
const Fields &fields() const;
CoordinateReferenceSystem crs() const;
WkbType wkbType() const;
DataProviderCapabilities capabilities() const;
qint64 featureCount();                      // 失败 -1
QRectF extent();                            // 空/失败返回 null rect
FeatureIterator getFeatures(const FeatureRequest &request);
bool addFeatures(QVector<Feature> &features);
bool deleteFeatures(const QList<FeatureId> &ids);
bool changeAttributeValues(const QHash<FeatureId, QHash<int, QVariant>> &changes);
bool changeGeometryValues(const QHash<FeatureId, Geometry> &geometries);
void close();
```

只读数据源把四个写方法实现成"写 error 并返回 false"即可，同时在 `capabilities()`
里只报 `Read`——界面据此禁用编辑入口。

一个 CSV 点表 Provider 的骨架（省略错误处理细节）：

```cpp
class CsvPointProvider : public core::DataProvider
{
    Q_OBJECT
public:
    explicit CsvPointProvider(const core::DataSourceURI &uri, QString *error)
    {
        mFields.append(core::Field(QStringLiteral("name"), core::FieldType::String));
        mFields.append(core::Field(QStringLiteral("lon"),  core::FieldType::Double));
        mFields.append(core::Field(QStringLiteral("lat"),  core::FieldType::Double));
        mCrs = core::CoordinateReferenceSystem::fromAuthId(QStringLiteral("EPSG:4326"));
        // 读文件、填 mFeatures ... 失败时 *error = ...; return;
        mOpen = true;
    }

    QString name() const override { return QStringLiteral("csvpoint"); }
    QString description() const override { return QStringLiteral("CSV 点表"); }
    bool isValid() const override { return mOpen; }
    const core::Fields &fields() const override { return mFields; }
    core::CoordinateReferenceSystem crs() const override { return mCrs; }
    core::WkbType wkbType() const override { return core::WkbType::Point; }
    core::DataProviderCapabilities capabilities() const override { return core::DataProviderCapability::Read; }

    qint64 featureCount() override { return mFeatures.size(); }
    QRectF extent() override { /* 遍历算包围盒 */ return mExtent; }
    core::FeatureIterator getFeatures(const core::FeatureRequest &request) override;

    bool addFeatures(QVector<core::Feature> &) override { return false; }
    bool deleteFeatures(const QList<core::FeatureId> &) override { return false; }
    bool changeAttributeValues(const QHash<core::FeatureId, QHash<int, QVariant>> &) override { return false; }
    bool changeGeometryValues(const QHash<core::FeatureId, core::Geometry> &) override { return false; }
    void close() override { mOpen = false; }

private:
    core::Fields mFields;
    core::CoordinateReferenceSystem mCrs;
    QVector<core::Feature> mFeatures;
    QRectF mExtent;
    bool mOpen = false;
};
```

迭代器要自己实现一个后端：

```cpp
class CsvIteratorBackend : public core::FeatureIteratorBackend
{
public:
    explicit CsvIteratorBackend(const QVector<core::Feature> &features)
        : mFeatures(features) {}

    bool next(core::Feature &feature) override
    {
        if (mIndex >= mFeatures.size())
            return false;                 // false + lastError 为空 = 正常结束
        feature = mFeatures.at(mIndex++);
        return true;
    }
    void close() override { mIndex = mFeatures.size(); }
    bool isValid() const override { return true; }
    QString lastError() const override { return QString(); }

private:
    QVector<core::Feature> mFeatures;     // 值拷贝：迭代器不能比 Provider 活得久
    qsizetype mIndex = 0;
};

core::FeatureIterator CsvPointProvider::getFeatures(const core::FeatureRequest &)
{
    return core::FeatureIterator(std::make_unique<CsvIteratorBackend>(mFeatures));
}
```

构造几何用 `core::Geometry::fromWkt` / `fromWkb` / `fromGeoJson`：

```cpp
core::Feature f;
f.setId(core::FeatureId(1));
f.setGeometry(core::Geometry::fromWkt(QStringLiteral("POINT(113.9 30.0)"), nullptr));
f.setAttributes({QStringLiteral("黄鹤楼"), 113.9, 30.0});
```

> 坐标系白名单：主程序只认 EPSG:4326/4490（经纬度直通）与 3857/900913（Web 墨卡托反算）。
> 其它 CRS 会在导入图层时被明确拒绝，不要指望"看起来对"。

---

## 8. 调试

### 8.1 看日志

插件的 `host->log()` 与主程序自己的 qInfo 都带前缀：

```
[plugin] 示例插件初始化完成：已注册 demo: 数据源与 1 条命令
插件已加载: 示例插件 v1.0.0
插件 ABI 不匹配，已跳过: ...\plugins\foo.dll
    插件以 Qt 6.10.1 / MSVC 1944 / Release / 工程 100 构建，
    主程序为 Qt 6.10.1 / MSVC 1944 / Debug / 工程 100
```

第二条那种日志会把你需要的信息一次性说完，遇到问题先找它。

### 8.2 看「插件 → 管理并安装插件…」

列表里的状态与最后一列就是加载结论：已加载 / 已禁用 / ABI 不匹配 / 初始化失败 / 加载失败 /
不是插件。选中一行，右侧有完整路径和构建标识。

### 8.3 用测试断言"注册真的生效"

主仓库的 `tst_pluginhost` 会真实加载一个插件并断言
`createProvider("...")` 能创建出对象——这是"注册进了宿主的表"唯一的机器证据：

```bat
set OSM_WB_TEST_PLUGIN_DIR=<构建目录>\plugins
ctest --test-dir build/ninja-release -R tst_pluginhost --output-on-failure
```

### 8.4 常见错误对照

| 现象 | 原因 | 处理 |
|------|------|------|
| 菜单里没有我的命令 | `initialize()` 失败，或 `menuPath` 不含 `/` | 看管理器里的"说明"列 |
| 状态"不是插件" | IID 写错 / 漏 `Q_INTERFACES` / 没 moc | 逐字核对 IID |
| 状态"ABI 不匹配" | 工具链、配置、版本号不一致 | 按第 3 节对齐；看日志里的双方标识 |
| 状态"加载失败"，提示缺 DLL | 插件依赖的第三方 DLL 不在搜索路径 | 把依赖放到插件 DLL 旁边或 exe 目录 |
| 勾选后没变化 | 设计如此 | 重启程序 |
| 卸载后文件还在 | 设计如此 | 重启后删除 |

---

## 9. 分发

用户拿到的应该是一个压缩包，解压到主程序的 `plugins/` 下（或提供一个只含 DLL 的 ZIP，
让用户用「从 ZIP 安装…」）。里面至少要有：

```
osm_plugin_hello.dll
（以及你自己依赖的第三方 DLL —— 不要假设用户机器上有）
```

不要把 `osm_core.dll`、`Qt6*.dll` 打进插件包：它们由主程序提供，重复放置会导致版本分叉。

---

## 10. 版本升级时会怎样

主程序升级后，用旧工具链或旧版本号编译的插件会被**拒绝加载**，而不是带着隐患运行。
这是有意的：跨版本 ABI 兼容在这个项目里没有承诺。升级主程序后，请用新头文件与新的
`OSM_WB_VERSION_NUMBER` 重新编译插件。

`IPlugin` 接口本身只会在语义破坏时递增 IID 尾号；新增能力优先走"新接口 + 可选实现"，
不往 `IPlugin` 里加纯虚函数。
