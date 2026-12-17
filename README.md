# OSM 数据工作台（osm_workbench）

性能优化（2026-12-01）：密集空间查询使用位图去重；不透明道路采用小批次绘制，半透明道路保留原有混合分组；标注先裁剪可见线段并支持取消；首次地图请求立即调度，导航复用已有画面；导出复用有效解析缓存。实测数据、适用范围与复测命令见 [性能验证报告](docs/reports/performance-20261201.txt)。速度比较请使用 Release 构建。

插件：程序支持第三方扩展——插件可以注册自己的命令（出现在「插件」菜单、插件工具栏与工具箱）和新的数据源 scheme。插件是独立工程，源码不进本仓库，用 `osm_core` 的导入库链接；启用/禁用/安装/卸载都在重启后生效（Qt 无法安全热卸载插件）。开发步骤、CMake 模板与排错表见 [插件开发指南](docs/plugin-development.md)，机制与取舍见 [插件系统设计](docs/design/plugin-system.md)。

可选增强：[离线道路参照与提取证据](docs/design/quality-evidence.md)支持参考覆盖率、匹配道路位置偏差和缺失引用边界核对。GUI 在“评分方案与参数…”选择证据清单，CLI 使用 `--quality-evidence manifest.json`；默认独立展示，显式设置 `roadReference.scoreAccuracy: true` 后，道路参照符合率参与准确性维度和参考总分。[天地图分块评分流程](docs/design/reference-road-scoring.md)支持本地已有图幅和独立复算；不把参照符合率解释为实地真值准确率。`data/sample/quality-evidence` 提供人工合成样例验证流程。

[本地复核工具](docs/design/quality-local-validation.md)支持 PBF 头部来源声明核查、固定时点的参数敏感性实验，以及缺失引用分类与对象 ID 样例。CLI 使用 `--quality-at` 固定评价时点；这些复核结果不冒充现实准确率或已校准参数。

[道路样本核验流程](docs/design/road-review-workflow.md)增加可配置的分类筛选、匹配候选、分层抽样、离线核验页面和审核 CSV 导入统计。候选不自动计为正确，未审核结果显示 N/A；该流程输出独立样本报告，不替换四维规则总分。

已实现四维数据质量评分：完整性、准确性、一致性、时效性，默认权重为 40% / 25% / 20% / 15%。导入文件后使用“数据质量评分”或质量仪表盘的“检查并生成评分”；自动清洗后会刷新评分并保留首次基线。CLI 可使用 `osm_cli <文件> --quality`；GUI“导出评分报告…”和 CLI `--quality-report report.html`（或 `.json`）可导出评分依据。缺少时间等元数据时显示 N/A 和覆盖率；准确性为规则符合率，包含零长度线段检查。公式、适用范围与 OSMX v1/v2 兼容说明见 [四维评分说明](docs/design/quality-scoring.md)。

质量仪表盘的“评分方案与参数…”支持通用、道路命名、建筑地址、POI 名称方案，以及自定义属性组合、四维权重、时效半衰期和时间分段；CLI 对应 `--quality-profile` 等参数。业务方案只调整属性完整性，其余检查覆盖整份输入；必需属性是任务约定。报告同时展示五类时间分布、可评估权重和未进行实地准确性核验的说明。参数随文件图层写入 `.osmwp` 工程，重新打开后恢复；评分结果与首次基线重新计算。

图层样式可配：在左侧图层面板右键图层 →「属性…」，打开 ArcGIS 风格的图层属性对话框（常规 / 数据源 / 显示 / 符号系统 / 字段）。符号系统页支持「单一符号」与「按类别」两种口径、逐类别的描边与填充、线宽线型、点符号直径、图层透明度、可见缩放范围，并内置若干开源地图配色样式集（OSM Carto、OSM Bright、Positron、Dark Matter，出处与许可显示在对话框内）。样式按图层保存在 `.osmwp` 工程里，渲染、概览与图层预览共用同一份配置。详见 [图层样式设计](docs/design/layer-styling.md)。

OSM 数据导入与处理工具：OSM XML/PBF 解析、.osmx 中间格式、统计与拓扑质检，并向通用 GIS 核心库演进（QGIS 风格的数据模型与数据提供抽象）。

技术栈：Qt 6.5+ / C++17 / CMake / Qt Test；GUI 基于 QtWidgets（`QMainWindow` + 停靠面板，仿 merkaartor 的桌面 GIS 布局），目标平台 Windows 桌面。可选依赖：GEOS（几何计算，已接入）、SpatiaLite（SQLite 空间扩展，已接入）、PostgreSQL + PostGIS（已接入）。

## 目录结构

```
osm_workbench/
├── CMakeLists.txt              # 顶层构建配置
├── CMakePresets.json           # 构建预设（vs2022 / ninja-debug / ninja-release）
├── scripts/                    # 本地构建运行脚本（env / build / run / test）
├── build_cli.bat               # 构建 osm_cli 并立刻跑一遍
├── .vscode/                    # VS Code：预设、IntelliSense、调试配置
├── docs/
│   ├── design/                 # 设计文档
│   ├── plugin-development.md   # 插件开发指南（写给插件作者）
│   ├── reports/                # 解析与质检测试报告
│   └── superpowers/            # 开发流程文档（规范与实现计划）
├── src/
│   ├── core/                   # 核心静态库 osm_core（QtCore + 可选 GEOS，无 GUI 依赖）
│   │   ├── data/               # 数据层：数据模型与几何
│   │   │   ├── feature/        #   要素模型：Feature / Fields / FeatureId
│   │   │   ├── geometry/       #   几何与坐标系：Geometry / WkbType / CRS（GEOS 封装）
│   │   │   └── osm/            #   OSM 专用模型：OsmData / Node / Way / Relation
│   │   ├── io/                 # IO 层：数据进出边界
│   │   │   ├── parser/         #   OSM XML / PBF 解析器
│   │   │   ├── format/         #   .osmx 二进制读写 + JSON 导出
│   │   │   └── provider/       #   DataProvider 抽象族（内存 / SQLite / PostgreSQL，已实现）
│   │   ├── algo/               # 算法层：对数据做计算
│   │   │   ├── stats/          #   统计：元素计数、标签分布
│   │   │   ├── qa/             #   质检：拓扑检查（悬挂边 / 孤立节点 / 重复节点）与属性检查
│   │   │   └── cleaner/        #   清洗：孤立节点删除 / 重复节点合并 / 悬挂端点吸附
│   │   └── layer/              # 图层层：VectorLayer / EditBuffer（规划中）
│   ├── app/                    # GUI 程序 osm_workbench
│   └── cli/                    # 命令行程序 osm_cli
├── tests/                      # Qt Test 单元测试 + CLI 集成测试
├── data/
│   └── sample/                 # 小型样例 .osm（随仓库提交）
└── resources/                  # 翻译文件
```

### 通用 GIS 核心库（演进中）

`src/core` 同时承载两类代码：OSM 专用模块（`osm::` 命名空间）与面向地图编辑的通用 GIS 核心（`core::` 命名空间）。通用核心的设计与进度见 [docs/design/core-library-design.md](docs/design/core-library-design.md)；数据提供抽象的本轮方案见 [docs/superpowers/specs/2026-10-19-data-provider-design.md](docs/superpowers/specs/2026-10-19-data-provider-design.md)。

| 模块 | 状态 |
|------|------|
| `FeatureId` / `Fields` / `Feature` | 已实现，含单元测试 |
| `Geometry` / `WkbType`（GEOS 封装） | 已实现；未装 GEOS 时为桩实现 |
| `CoordinateReferenceSystem` | 已实现（authId 级表示） |
| `CoordinateTransform` | 待实现（依赖 PROJ） |
| `DataSourceURI` / `FeatureIterator` / `DataProvider` / `DataProviderRegistry` | 已实现，含单元测试 |
| 内存 / SQLite+SpatiaLite / PostgreSQL+PostGIS Provider | 已实现；SQLite 需 SpatiaLite，PG 集成测试需 `OSM_TEST_PG_URI` |
| `VectorLayer` / `EditBuffer` / `SpatialIndex` | 规划中 |

后续子系统约定位置：

| 子系统 | 位置 |
|--------|------|
| 数据清洗 | `src/core/algo/cleaner/` |
| 坐标转换/几何 | `src/core/data/geometry/`（已建，类逐步落地） |
| 数据提供（内存 / SQLite / PostgreSQL） | `src/core/io/provider/`（已实现） |
| 标准化导出 | `src/core/io/format/` |
| PBF 解析 | `src/core/io/parser/pbf/`（已建） |
| 质量可视化仪表盘 | `src/app/` 内独立 view 类 |

### 数据提供（DataProvider）

`core::DataProviderRegistry` 按 URI scheme 创建三类 Provider，统一提供元数据、流式过滤（bbox / fid / limit / 属性子集）、完整 CRUD 与事务：

| 类型 | URI 示例 |
|------|----------|
| 内存 | `memory:?crs=EPSG:4326&geometry=Point&field=name:String&field=lanes:Int32` |
| SQLite / SpatiaLite | `sqlite:///D:/data/city.sqlite?layer=roads&key=fid&geometry=geom` |
| PostgreSQL / PostGIS | `postgresql://user:pass@localhost:5432/osm_test?layer=roads&schema=public&key=id` |

- 只打开已存在的空间表，不负责建库/建表/建空间索引；SQLite 需要 SpatiaLite 元数据，PostgreSQL 需要 PostGIS。
- 主键必须是整数（`FeatureId` 为 `qint64`）：SQLite 默认 `fid`，PostgreSQL 默认取单列整数主键，也可用 `key=` 指定；没有可用主键时 Provider 判为无效。
- `crs=` 缺省时按 srid 映射为 `EPSG:<srid>`；`filterRect` 使用 Provider CRS，不做坐标转换。
- 批量写默认原子（外层无事务时自动包一层，已有事务时用 SAVEPOINT）；未知 fid 视为整批失败。
- 密码只存在于 URI 中；输出日志请用 `DataSourceURI::toMaskedString()`，PostgreSQL 的错误信息不会回显密码。

## 构建与运行

### 编译环境

目标平台为 Windows x64 桌面，工具链为 MSVC + Qt 6。下表是当前实际验证过的环境，括号内为工程要求的最低版本：

| 项目 | 版本 / 说明 |
|------|-------------|
| 操作系统 | Windows 11 x64（10.0.26300）；Windows 10 x64 亦可（最低 Windows 10 1809，受 Qt 6 限制） |
| 架构 | x64（脚本固定调用 `vcvars64.bat`，未提供 32 位 / ARM 构建） |
| 编译器 | Visual Studio 2022 Community 17.14，MSVC 14.44.35207（`_MSC_VER` 1944），C++17（最低 C++17） |
| Qt | 6.10.1 `msvc2022_64`（最低 6.5；需要 Core / Widgets / LinguistTools / Test / ZlibPrivate / Sql 组件） |
| CMake | 4.3.2（最低 3.25，见 `CMakeLists.txt` 与 `CMakePresets.json`） |
| Ninja | 1.13.2（仅 `ninja-*` 预设需要；`vs2022` 预设走 Visual Studio 生成器，不需要 Ninja） |
| Windows SDK | 随 Visual Studio 安装的 Windows 10/11 SDK（`vcvars64.bat` 自动注入） |
| 可选依赖 | GEOS（实测 `D:\geos\build`）、SQLite（实测 `D:\anaconda3\Library`）、SpatiaLite（实测 `D:\QGIS\bin`）、PostgreSQL + PostGIS（未设时对应能力降级，见下文环境变量表） |

约束与注意事项：

- **仅验证 MSVC 工具链**：未在 MinGW / Clang / Linux / macOS 上构建或测试；`scripts\*.bat` 依赖 `vswhere.exe` 自动探测 Visual Studio 并调用 `vcvars64.bat`（可用 `VCVARS_DIR` 手动覆盖）。
- **Qt 与编译器必须配套**：Qt 要用 `msvc2022_64` 套件，并与编译器 ABI 一致；插件与主程序还须同一 Qt 版本、同一 MSVC 工具集（`_MSC_VER` 一致），否则加载时会被拒绝或崩溃，见[插件开发指南](docs/plugin-development.md)。
- **所有依赖都是本地安装**：仓库不保存任何机器绝对路径，路径全部经环境变量（`OSM_QT_ROOT` 等）注入，见下文。

仓库根目录提供了一组脚本，不写死任何机器路径：克隆后至少设置 `OSM_QT_ROOT`（指向 Qt 安装目录），Visual Studio 位置由脚本自动探测，不用手动进 MSVC 环境、不用手填 Qt 路径：

```bat
scripts\build.bat                          :: 配置 + 构建 Debug（产物 build\ninja-debug\）
scripts\build.bat release                  :: 配置 + 构建 Release（build\ninja-release\，压测用）
scripts\run.bat                            :: 启动 GUI
scripts\run.bat data\sample\sample.osm     :: 启动并直接打开该文件
scripts\test.bat                           :: 构建 + 跑全部测试
build_cli.bat data\sample\sample.osm --stats   :: 构建 osm_cli 并立刻跑一遍
```

环境变量一览（可选依赖不设置时，对应能力自动降级或关闭）：

| 环境变量 | 用途 | 不设置时 |
|----------|------|----------|
| `OSM_QT_ROOT` | Qt 6 安装目录 | **必须设置** |
| `OSM_GEOS_ROOT` | GEOS 安装/构建目录（含 `geos-config.cmake`） | 几何模块退化为桩实现，GEOS 相关测试跳过 |
| `OSM_SQLITE_ROOT` | sqlite3 头文件 / 导入库 / DLL 根目录 | SQLite Provider 不编译，`sqlite` 注册项与集成测试自动关闭 |
| `OSM_SPATIALITE_ROOT` | `mod_spatialite.dll` 及其依赖目录 | 按名字 `mod_spatialite` 走 PATH；找不到时 SQLite 空间库打不开 |
| `OSM_PG_ROOT` | PostgreSQL 安装目录（提供 `libpq.dll`） | QPSQL 驱动可能无法加载（`Driver not loaded`） |
| `OSM_TEST_PG_URI` | PostgreSQL 集成测试连接串 | PostgreSQL 集成测试自动跳过 |
| `VCVARS_DIR` | 覆盖 Visual Studio 构建环境探测 | 自动探测 |

在「系统属性 → 环境变量」里设为用户变量（或在 shell 里 set，之后重开终端/编辑器）：

```bat
set OSM_QT_ROOT=D:\Qt\6.10.1\msvc2022_64
set OSM_GEOS_ROOT=D:\geos\build
:: 数据提供 Provider 的运行时依赖
set OSM_SQLITE_ROOT=D:\anaconda3\Library
set OSM_SPATIALITE_ROOT=D:\QGIS\bin
set OSM_PG_ROOT=D:\PostgreSQL
set OSM_TEST_PG_URI=postgresql://user:pass@localhost:5432/osm_test
```

这些变量会被三处共用：

- 脚本构建与运行：`scripts\env.bat`、`scripts\run.bat`——注入 Qt、GEOS、SQLite、SpatiaLite、PostgreSQL 的 DLL 目录（按顺序追加，SpatiaLite 复用项目的 `geos_c.dll`）；
- CMake 配置：顶层 `CMakeLists.txt` 在未显式传 `CMAKE_PREFIX_PATH` 时读取 `OSM_QT_ROOT` / `OSM_GEOS_ROOT` / `OSM_SQLITE_ROOT`（预设/Qt Creator 传入的 `CMAKE_PREFIX_PATH` 优先），因此 `CMakePresets.json` 不含绝对路径；
- VS Code 调试：`launch.json` 用 `${env:...}` 拼 Qt、GEOS、SQLite、SpatiaLite、PostgreSQL 的 DLL 路径。

装多个 Qt 版本时，把 `OSM_QT_ROOT` 指到你要用的那个；需要机器本地覆盖预设时可用 `CMakeUserPresets.json`（已加入 .gitignore）。

### CMakePresets.json

预设是上面这些脚本的底层，也可以直接用：

| 预设 | 生成器 | 说明 |
|------|--------|------|
| `vs2022` | Visual Studio 17 2022 | **不需要 vcvars**，任意终端都能配置构建；产物在 `build/vs2022/<Debug\|Release>/` |
| `ninja-debug` | Ninja | 增量构建最快，但要求 PATH 里有 `cl.exe`，得先过 `scripts\env.bat` |
| `ninja-release` | Ninja | 同上，Release 配置 |

```bash
cmake --preset ninja-debug && cmake --build --preset ninja-debug
cmake --preset vs2022 && cmake --build --preset vs2022-debug    # 免 vcvars 的那条路
ctest --preset ninja-debug
```

### VS Code

`.vscode/` 里已配好：CMake Tools 直接读 `CMakePresets.json`（打开工作区就能选预设配置构建，无需手工填 Kit）、IntelliSense 走 CMake Tools 的编译数据库、F5 可调试 GUI 与 CLI（`launch.json` 通过 `${env:OSM_QT_ROOT}` 把 Qt 的 bin 加进 PATH，否则会以「找不到 Qt6Cored.dll」启动失败；使用前需已设置该环境变量）。

### 关于 .bat 的编码（改脚本前必读）

`*.bat` 一律存成 **CRLF 换行 + GBK 编码**，两者都不能被改写，否则症状都不指向真正的原因：

- 存成 UTF-8：`cmd.exe` 按 OEM 代码页（中文 Windows 为 936）逐行读文件，中文变乱码，还会连带吃掉紧随其后的字节；
- 存成 LF 换行：`cmd.exe` 读串行，把半行文本当成命令执行，报一堆 `'xxx'` 不是内部或外部命令。

编辑器保存和 `sed` 之类的文本工具都可能把这两样改掉（VS Code 已通过 `.vscode/settings.json` 的 `"[bat]": { "files.encoding": "gbk" }` 固定住）。若还是被改坏了：

```bat
python scripts\reencode_bat.py
```

### 不依赖脚本的手动构建

```bash
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Debug     # Qt 路径自动取自 OSM_QT_ROOT
cmake --build build
ctest --test-dir build --output-on-failure
```

Ninja 要求 `cl.exe` 已在 PATH 里（先跑一次 `vcvars64.bat`），否则会以 `fatal error C1083: cannot open include file: 'type_traits'` 失败。也可以用 Qt Creator 或 Visual Studio 直接打开 `CMakeLists.txt`。

## 命令行工具

```
osm_cli <input.osm|input.pbf|input.osmx> [-o out.osmx] [--json out.json] [--stats]
        [--topology] [--topology-csv out.csv] [--clean]
        [--nav out.osmnav]
```

- `<input>`：输入文件（.osm XML、.pbf 二进制或 .osmx 中间格式）
- `-o/--output <file>`：输出 .osmx 中间格式
- `--json <file>`：导出 JSON 调试文件
- `--nav <file>`：导出标准化导航数据 `.osmnav`（路网 / POI / ID 偏移索引 / 名称倒排索引）
- `--stats`：打印统计（节点/路径/关系数、标签分布 Top20、耗时、峰值内存）
- `--topology`：拓扑检查（悬挂边 / 孤立节点 / 重复节点），打印摘要与每类前 30 条明细
- `--topology-csv <file>`：把完整问题清单写成 CSV（UTF-8 BOM，Excel 可直接打开）
- `--clean`：自动清洗（删除孤立节点 / 合并重复节点 / 吸附确认断链的悬挂端点），清洗后的数据用于后续 `-o`、`--json` 与 `--stats`；末尾打印修复统计与复检结果
- `--coord <from>:<to>`：基准面转换，取值 `wgs84` / `gcj02` / `bd09`，如 `wgs84:gcj02`
- `--project <to3857|to4326>`：投影转换；`to4326` 只用于点表，图层里的坐标本身就是经纬度
- `--point <a,b>`（可重复）/ `--points <file>`：点表输入；`--coord` 与 `to3857` 时是 `经度,纬度`，`to4326` 时是 `E,N`
- `--input <file>`（可重复）：图层级批量转换，遍历 `.osm/.pbf/.osmx` 里的全部节点，需配合 `--coord` 或 `--project`；结果按节点 id 升序写出，不修改源文件
- `--csv <file>`：把转换结果写成 CSV（UTF-8 BOM）。这是 CLI 的「转换报告」格式（含源坐标、目标坐标与偏移）；GUI「导出图层…」写的是图层本身（`节点ID,经度,纬度` 或 `节点ID,EPSG3857_E,EPSG3857_N`），两者用途不同
- 图层级转换（`--input`）结束时额外打印**转换耗时**与**峰值内存**（含解析与写盘，与 `--stats` 同一口径）
- 退出码：0 成功 / 1 处理错误 / 2 参数错误

示例：

```bash
osm_cli data/sample/sample.osm -o out.osmx --json out.json --stats
osm_cli data/sample/sample.osm --nav out.osmnav
osm_cli data/sample/topology_sample.osm --topology
osm_cli data/hubei260926/hubei-260926.osm.pbf --topology --topology-csv docs/reports/topology_hubei.csv
osm_cli data/sample/topology_sample.osm --clean -o cleaned.osmx
```

拓扑检查的口径（阈值、截断上限、真实数据结果）见 [docs/reports/topology_hubei.md](docs/reports/topology_hubei.md) 与 [docs/design/architecture-and-optimization.md](docs/design/architecture-and-optimization.md) 的「质检模块」一节；自动清洗的策略、真实数据效果与数字对账见 [docs/reports/auto-clean_hubei.md](docs/reports/auto-clean_hubei.md)。

## GUI

**工具箱与独立组件布局**：右侧“工具箱”集中放置拓扑检测、道路属性检查、质量评分、自动清洗、坐标与投影、批处理等分析处理工具，支持搜索；双击条目或选中后按 Enter 运行，搜索框中也可按 Enter 运行当前匹配工具。格式化导出不再占工具箱分组：右键左侧图层 →「导出」，即可对**当前图层**导出 OSMX / JSON / 标准化导航数据 / GeoJSON；SQLite、PostgreSQL/PostGIS 收在二级「数据库」菜单里（与「文件 → 导出到数据库」同一结构），自定义文本格式仍以“规划中”条目显示说明。顶部「工具箱 / 数据概览 / 质量评分 / 要素编辑 / 检查结果」五类组件默认统一停靠在右侧；用户拖动过的布局会经 `QSettings` 记忆，重启后保持，「视图 → 重置界面布局」可回到右侧默认。文件操作、地图导航、基础编辑和视图命令放在常用工具栏或菜单中，不进入工具箱。

“组件”快捷栏提供“数据概览 / 质量评分 / 要素编辑 / 检查结果”入口，与处理工具分开。左侧为图层、数据浏览与概览；评分和编辑默认与工具箱同列，可拖动标题栏停靠或浮动，也可关闭后从组件栏或“视图 → 面板”重新打开。检查明细按需显示在底部结果区。组件的位置和显隐随窗口布局保存；“视图 → 重置布局”恢复默认分区。打开编辑组件不会自动修改数据，原有编辑会话与导出流程继续有效。

**用户手册、引导与帮助**：按 `F1` 或「帮助 → 使用说明」打开可检索的用户手册（左侧目录、右侧正文、跨章节查找），手册源文件为 `docs/user-manual.md`，构建时编入 Qt 资源，程序内查看与导出使用同一份内容。首次启动自动播放六步操作引导（打开文件 → 图层 → 概览 → 工具箱 → 导出 → 帮助），目标按钮/面板会高亮；跳过后不再自动弹出，可从「帮助 → 操作引导」随时重播，取消勾选“以后启动时自动显示”可保留自动播放。「帮助 → 生成用户手册…」把手册导出为 Markdown、HTML、Word 可直接打开的 `.doc`，并附一份实时遍历功能目录生成的 `功能清单.csv`。`Ctrl+F1` 打开可搜索的快捷键一览，覆盖菜单命令与滚轮、中键、Esc 等画布手势；启动时还会检查功能目录是否存在重复快捷键。错误提示统一为“原因 + 建议 + 查看事件日志”：一般信息走状态栏与事件日志，不打断操作；解析/导出/数据库等阻塞性失败才弹模态框。主题提供「跟随系统 / 浅色 / 深色」三选一（`Ctrl+Shift+T` 快速切换），系统主题变化时立即生效。

处理任务时，地图上方显示紧凑的单行进度提示，包含旋转状态图标、阶段名称、橙色进度条、百分比及取消按钮；宽度足够时显示已用时间，悬停可查看完整阶段、文件名和用时。完成或取消后短暂保留结果状态，再自动收起。工具箱分类图标、轻圆角和统计卡片的柔和装饰沿用现有深浅色及橙色强调色。

概览默认折叠重复的解析详情，评分组件优先展示参考总分、四维评分和主要问题；问题分布、修复对比以及评分依据、参数和参照证据可按需展开。窄评分窗口自动上下排列图表，检查表格行高与坐标列宽按字体计算。

工具箱的“最近使用”保存最近 5 个处理工具，“收藏工具”最多保存 10 个入口；选中工具后点击下方收藏按钮，或右键收藏，重启后仍会保留。收藏和最近入口与目录、菜单共用同一个动作，规划工具及其说明接口继续保留。

拓扑和道路属性结果旁提供定位、编辑与重新检查入口。编辑组件提供“复检当前图层”；表单尚未应用时禁止复检并提示先应用。应用或撤销编辑后，旧结果标记为失效，复检使用当前工作区数据刷新检查及评分。

启动 `osm_workbench.exe`（也可直接 `osm_workbench.exe <文件>`，或把文件拖到窗口里）：添加一个或多个 .osm/.pbf/.osmx 文件 → 自动逐个后台解析（可取消）→ 右侧「概览」「标签分布」面板出数，「图层」面板在左侧。解析完成后点工具栏「导出…」，保存对话框里同时给出 OSMX 二进制中间格式与 JSON 调试文件两种过滤器，在对话框里选；已经知道自己要哪种格式时也可以走菜单「导出为 OSMX…」「导出为 JSON…」（后者快捷键 `Ctrl+E`）直接指定。导出在后台线程重新全量解析数据并写出（大文件会先弹确认提示；JSON 导出为流式写入，内存占用常量级）。

**文件图层**：左侧“添加…”或工具栏“打开…”均可多选文件，也可以一次拖入多个文件。每个文件作为独立图层叠加在同一地图中，不合并不同文件的 OSM ID。勾选文件名控制整个文件的显示；展开后可分别勾选节点、路径和关系。单击选中文件后，右侧概览、标签统计和拓扑检查均针对该文件，已完成的解析与拓扑结果会保留，切换不必重新解析。双击文件名或点击“定位”缩放到该文件，工具栏“适应窗口”查看全部可见文件。右键可上移、下移调整叠放顺序（列表顶部位于最上层）；“移除”仅从工作区移除图层，不删除源文件。“文件 → 新建”清空所有图层。重新添加同一文件会选中已有图层，需要更新内容时选中它按 `F5` 重新解析。图层及显隐状态保留在当前会话中。

**地图显示**：解析完成后，中央画布自动适应数据范围，显示道路、建筑、水域、绿地和可用的多多边形关系（包括内环孔洞）。滚轮以鼠标所在位置为中心缩放，按住左键或中键拖动，工具栏“适应窗口”恢复全图；左侧图层勾选控制节点、路径和关系。节点在较大比例尺显示，质检问题点继续叠加在地图上。地图直接绘制文件内的矢量要素，无需联网底图。为解析节点引用和生成几何，加载阶段需要完整读取要素，因此峰值内存高于原来的纯统计模式；几何生成完毕后会释放完整要素，仅保留显示几何与统计。

**大地图首屏**：定位或切换大图层后先显示道路、水系等快速概览，后台逐步补齐当前视野的细节，画布会提示“正在绘制地图细节”。不必等待所有建筑和路径绘制完成才看见地图。远景中小于像素的要素会暂缓绘制，放大后恢复；这只影响画面，不修改源数据、统计、导出或拓扑结果。

**大地图交互**：地图在专用后台线程绘制，拖动和缩放时立即变换上一张地图预览，短暂停顿后补齐当前视野的细节。连续操作会合并请求并取消旧任务；切换文件、图层或主题时丢弃过期画面。解析时建立路径和节点的空间网格索引，显示时仅查询视野附近的数据；长路径按屏幕误差选择预先简化的显示几何，放大后恢复原始细节。上述简化只影响显示，不修改源数据、导出结果或拓扑检查。

**拓扑检查**（作业2 第一条）：「工具 → 数据清洗与质检（作业2） → 悬挂边检测 / 孤立节点检测 / 重复节点检测」三条命令共用一个后台任务——界面显示使用几何与汇总数据（`OsmData::summaryOnly`），检查优先复用最近的完整解析快照，缓存不可用时才读取源文件，并把三项算完按文件缓存（第二次起只是切标签页，不重新解析）。结果落在右侧「拓扑检查」面板：顶部摘要行（三类计数、扫描要素数、耗时），下面三个标签页表格，双击某行定位到画布（画布标出问题点位置），底部「导出清单…」导出与 CLI `--topology-csv` 完全相同的 CSV。切换文件显示对应缓存，重新解析时清空该文件的结果。

**自动清洗**（作业2）：「工具 → 数据清洗与质检（作业2） → 一键自动清洗」。后台一次完成「检查 → 清洗 → 复检」：先按与检测完全相同的口径拿到问题清单，再依次删除孤立节点（无标签且无任何引用）、合并重复节点（保留组内最小 ID，其余节点的标签按键补齐、路径与关系的引用改指保留节点）、吸附悬挂端点（只处理邻域内确实还有别的道路却没接上的「确认断链」：把端点搬到最近线段的投影点；投影落在既有顶点 0.5 m 内——即重复节点的判定阈值——时直接共用该顶点，避免吸附自己造出重复节点）。「待确认」的合法尽头路、非道路路径、桥梁/隧道/分层道路按策略保持原样，统计里单独列出跳过量。清洗结果写进当前文件图层的工作区数据、源文件不变，用「文件 → 导出…」导出左侧勾选的文件即可保存；导出完成的事件日志会写明**实际写进文件的要素数**与**数据来源**（是否用了工作区数据），拿它和清洗前的统计一比即可确认导出的是不是清洗后的数据。右侧「拓扑检查」面板随即显示清洗之后仍然存在的问题。

**坐标转换与投影**（作业3）：「工具 → 坐标与投影（作业3）」或右侧「工具箱 → 坐标与投影」里有**两个独立工具**——「坐标转换」只做基准面互转（WGS84 / CGCS2000 / GCJ02 / BD09），「投影转换」只做经纬度到投影平面（EPSG:3857 Web 墨卡托、EPSG:3395 World Mercator、WGS84 UTM 1–60 带南北半球、CGCS2000 3° 高斯-克吕格 CM 75E–135E，EPSG:4534–4554）。工具箱里双击工具、或点右侧面板对应按钮，都会直接弹出该工具的对话框；两个工具的目标列表严格分开，不会出现「坐标转换里选投影」这种混用；投影工具的列表按 WGS 84 / CGCS2000 分组折叠，展开后再选具体带号。它对应 QGIS 的「重投影图层」（`native:reprojectlayer`）而不是只改标签的「设置图层 CRS」：选输入图层与目标坐标系后，后台把整层数据换算成一张**完整的只读内存图层**加入左侧列表并完整显示（不抽样），源文件与工作区数据都不改写；图层有编辑/自动清洗结果时转的是那份工作区数据。需要落盘时右键该图层 →「导出」，可写 CSV 点表（地理坐标系为 `节点ID,经度,纬度`，投影坐标系为 `节点ID,<EPSG>_E,<EPSG>_N`）或 OSMX/JSON 中间格式；导出是独立动作，同一张图层可以反复导出，完成后在面板与状态栏给出节点数、路径数、用时与峰值内存。投影坐标系的数据里存米制值，画布仍按经纬度绘制（位置与源图层重合），导出文件里写的是 E/N。源坐标系**不用手选**：对话框按文件自动识别（OSM 的 lat/lon 规范上恒为 WGS84，范围明显是米制值时判为不可转换并禁用「确定」）。目标坐标系在对话框里按分组树展开：WGS 84 / CGCS2000 下分 Web 墨卡托、World Mercator、UTM 南北半球、3° 高斯-克吕格等子组，再展开选具体带号，避免一百多项平铺。GCJ02/BD09 不是 EPSG 坐标系（非线性加密），QGIS 里同样要靠插件，所以这里和 CLI 一样输出点表而不是 GeoJSON（RFC 7946 规定 GeoJSON 只能是 WGS84）。

**多图层批量处理**（作业4）：「工具 → 工具与效率（作业4） → 批量处理…」或右侧工具箱的「效率与配置 → 批量处理…」。窗口列出当前工作区的全部文件图层，可全选、全不选或逐层勾选；对选中的图层统一执行拓扑检查、道路属性检查、四维质量评分、自动清洗和坐标转换，任一阶段都可单独启用。处理逐层在后台执行：已应用的编辑或自动清洗结果优先使用，否则读取源文件；单层失败只记入结果表并继续后续图层。批次报告固定写出 UTF-8 BOM CSV，每个图层一行，包含检查计数、四维评分、清洗修复量、坐标转换信息、耗时、内存增量和输出路径。需要保留处理后数据时，可同时写出 OSMX 或 JSON 到独立目录；源文件与当前工作区不会被覆盖。

界面为 QtWidgets 原生实现（`src/app/ui/`）：`QMainWindow` + 可停靠面板 + 中央矢量地图画布，菜单栏/工具栏/停靠面板/状态栏齐备；布局、主题与最近文件经 `QSettings` 持久化，可用「视图 → 重置布局」还原。主题配色取自软件 logo：浅色为白色/浅蓝灰底 + 钴蓝 `#1A5EFF` 强调，深色用 logo 的深海军蓝底，另可跟随 Windows 深色/浅色设置。C++ 侧仍由 `AppController` 暴露状态与操作。

其余未实现的功能（第 2～4 次作业的其余清洗质检项、自定义文本导出，以及作业4的数据对比、性能配置等）已按作业分组摆进「工具」菜单与绘制工具栏，点开会弹出规划说明（所属作业 / 计划算法 / 预期输出 / 依赖模块）；帮助菜单下的「功能路线图」以表格形式列出全部条目。这些按钮与菜单项都由 `src/app/ui/featurecatalog.cpp` 这一份功能目录生成，算法模块落地后改 `status` 并在 `registerHandlers()` 里接上处理器即可启用。

## 中间格式 .osmx

自定义二进制格式：magic "OSMX"(4B) + version(quint32, LittleEndian) + 分段存储（header → nodes → ways → relations）。详见 [docs/design/osm-parser-design.md](docs/design/osm-parser-design.md)。

## 标准化导航格式 .osmnav（作业3）

`.osmnav` 把路网、POI 和查询索引统一到一个面向导航消费的派生文件中：256 字节定长头记录版本、坐标系、轴序、投影、生成时间、源文件和全部段偏移；路网段保存源 way ID、等级、名称、单双向、km/h 限速、首尾拓扑节点与完整折线；POI 段保存源 node ID、分类、名称、地址与坐标；索引段提供源 OSM ID → 记录偏移和规范化名称倒排索引。路网/POI 段保持顺序布局，既可流式遍历，也可通过索引按 ID 随机读取。

核心实现位于 `src/core/io/format/navformat.h`、`navdata.*`、`navwriter.*`、`navreader.*`。GUI 可通过「文件 → 标准化导航数据导出…」或工具栏「导出…」选择 `.osmnav`，后台合并左侧勾选的文件图层，并显示进度与结果。CLI 用法：

```bash
osm_cli data/sample/sample.osm --nav out.osmnav
```

CLI 会打印实际写入的路网/POI 数。完整字节布局、字段枚举、抽取规则、索引语义与版本策略见 [docs/design/navigation-data-format.md](docs/design/navigation-data-format.md)。

## 工程文件 .osmwp（只存配置，不存数据）

一个工作区（开了哪几个数据源、谁在上层、各自显示什么、当前选中哪个）可以整体存成 `.osmwp` 工程文件。工程文件**不包含任何要素数据**——打开时按路径重新解析各数据源，所以它通常只有几百字节，也不会因为源数据更新而过期。

| 命令 | 快捷键 | 位置 |
|------|--------|------|
| 打开工程… | `Ctrl+Shift+O` | 文件菜单 |
| 保存工程 | `Ctrl+S` | 文件菜单 |
| 工程另存为… | `Ctrl+Shift+S` | 文件菜单 |
| 注册 .osmwp 文件关联… | — | 工具 → 工程文件 |

- **双击打开**：第一次用之前点「工具 → 工程文件 → 注册 .osmwp 文件关联…」。只写 `HKEY_CURRENT_USER\Software\Classes`，不需要管理员权限，不影响其他用户；程序被移动过会判为未关联，点同一菜单可重新注册或取消关联。未注册时也可以用「打开方式 → 其他应用」指定 `osm_workbench.exe`。
- **路径策略**：优先存相对工程文件的相对路径（整个数据目录连工程一起搬走仍能打开），另存一份绝对路径兜底；源文件找不到时跳过，逐条写进事件日志并汇总提示一次，工程随即标记为「未保存」。
- **数据库图层**：保存的是连接参数与表名（PostgreSQL / SQLite），**不保存密码**。打开含数据库图层的工程时会先弹「连接数据库」对话框，输入密码并验证通过后才开始加载；点取消则工程不打开、当前工作区不受影响。恢复过程逐张表异步重连，按保存时的显隐落位。
- **不含的东西**：已应用的编辑（那属于数据，请用导出 `.osmx` / `.json` 保存）、数据库密码。保存工程时事件日志会说明「其中 N 个数据库图层只存连接参数（密码不落盘）」。
- 样例：`data/sample/sample.osmwp`。格式、字段表与版本约定见 [docs/design/project-file-format.md](docs/design/project-file-format.md)。

## 测试数据

- `data/sample/sample.osm`：手工构造的小型样例，覆盖 node/way/relation/标签
- `data/sample/topology_sample.osm`：故意构造的拓扑样例，含 1 处确认断链、1 处待确认尽头路、1 个孤立节点、1 组重复节点、1 个合法 POI 节点，用于单元测试断言与界面演示
- 城市级测试数据从 [Geofabrik](https://download.geofabrik.de/asia/china.html) 下载，不入 git，测试结果记录于 `docs/reports/`

**勾选图层导出**：导出左侧勾选的文件图层，多个文件合并为一个 `.osmx` 或 `.json`。未勾选文件不导出；节点、路径、关系子项仅控制地图显示，导出保留完整数据与引用。相同 ID 且内容一致的要素去重；冲突要素分配新的负数 ID 并同步更新引用，不覆盖或丢失其他文件的要素。源文件保持不变。已编辑图层使用工作区完整数据快照，未编辑图层从源文件读取；导出包含已应用的修改，并占用合并数据所需的内存。

**地图鼠标工具**：顶部箭头为选择工具，单击可见的节点、路径或面状关系后，画布高亮并自动打开右侧“要素信息”，查看所属文件、OSM ID、坐标或范围、节点/成员数量及原始标签。重叠位置最多列出最近的 32 个候选，点击列表切换高亮；Esc 或点击空白处清除选择。隐藏图层或重新加载会清除选择。小手工具按住左键平移，放大工具单击放大或拖框放大，缩小工具单击缩小或拖框按比例缩小（框中心移到画布中央）；滚轮缩放和中键平移在各模式下均可用。要素信息为只读，拖动地图不会移动数据。大数据远景为保持速度会隐藏节点，放大后可选择节点；点击查找使用空间索引，属性直接从显示场景读取，无需重新解析源文件。

**查找要素**：按 `Ctrl+F` 或「编辑 → 查找要素…」，画布右上角浮出查找栏（不占布局，`Esc` 或 `×` 收起）。输入名称后点「查找」（回车同效）即把视野缩放到命中的地物并选中它，命中的要素用定位环标出名字；命中多条时显示 `2/8`，用 `▲`/`▼` 循环翻，每次翻都重新定位。匹配规则一套输入框覆盖三种用法：名称按**包含**匹配、不区分大小写（查 `name`、`name:zh`、`name:en`、`ref`）；纯数字（可带 `#`）按 **OSM ID** 精确查；`amenity=school` 这种按**标签键值**查，只写 `name=` 表示「有这个键就行」。只搜**当前活动图层**，结果上限 500 条（超出时在计数后注明「仅前 500 条」）。查不到、未加载图层、表单有未应用改动都会在查找栏里给出明确提示，不弹对话框。已知边界：非 multipolygon 的关系（route、boundary 等）不进显示场景，因此搜不到也选不中；名称缺失的要素可用 ID 或标签找到。

**道路属性分析**：选中一个已解析的文件图层，在“工具 → 数据清洗与质检”中点击“道路名称缺失检测 / 道路等级推断 / 单行道标识校验”。后台优先复用最近解析快照，必要时读取 `.osm/.pbf/.osmx`，一次计算三项，在右侧“道路属性分析”展示文件名、全量计数、耗时和明细；选中行查看依据，双击有坐标的行定位。结果按文件缓存，切换菜单无需重读，重新解析会失效；可用取消按钮中断。每类最多保留 10000 条明细，超过时明确提示，汇总计数仍完整。

名称检查覆盖可通车道路，主干道缺名分为严重，其余提示；识别 `name/ref/name:*` 与 `noname=yes`，不强制中英文齐全，步行/自行车等道路豁免。等级推断面向缺少 `highway` 或标为 `highway=road` 且有道路证据的路径，排除建筑、水系、铁路等；结合端点邻路、名称/编号模式与长度/曲折度输出候选和启发式置信度（非统计概率），`unclassified` 是有效等级，不当作缺失。单行检查识别规范值及 `-1` 反向、motorway/环岛隐含单行、条件和可变方向，报告非法值、双向冲突与相邻单行边全部向内/向外的待核实节点；闭合单行道路本身合法，裁剪或数据缺失可能影响方向衔接判断。所有结果只作人工核实与属性补全建议，不写回或自动改动源文件。

单行标签依据：[OpenStreetMap oneway](https://wiki.openstreetmap.org/wiki/Key%3Aoneway)、[环岛](https://wiki.openstreetmap.org/wiki/Tag%3Ajunction%3Droundabout)。

**一键六项检查与提速**：工具栏新增“一键检查”，工具菜单中也有“一键运行六项检查”。一次完成悬挂边、孤立节点、重复节点、道路名称缺失、道路等级推断、单行标识校验，右侧“六项检查总览”展示全量计数与完成状态；每项的“查看”打开已有拓扑或道路属性明细。已完成的检查直接复用，取消或失败不会把未完成项目显示成零问题。

解析进度覆盖读取、地图几何、空间索引和统计整理全过程，只有全部准备完成才到 100%。道路与建筑几何按最多四个后台任务构建，绘制顺序保持稳定；标签统计合并到几何遍历，避免额外扫描全量数据。PBF 减少了块数据复制、坐标差分重复遍历和路径引用数组复制。拓扑检查保持原判据，复用不可变节点位置、收紧不可能命中的邻格与候选筛选；属性分析只对相关道路排序与分析。

系统内存预算允许时保留最近一份完整解析快照供检查复用，避免每次从 PBF/XML 重新读取。缓存通过规范路径、文件大小和修改时间校验；开启另一文件会替换，移除对应文件、清空工作区或退出会释放，释放过程在后台完成。缓存会增加最近文件的常驻内存；估算超过预算或可用内存不足时不保留，检查仍可通过一次读取正常执行。地图保留的是独立的只读显示数据，缓存不改变源文件、要素 ID、导出内容或检测规则。源文件更新后使用 F5 重新解析并刷新报告。

### 编辑节点、路线与区域

点击工具栏或“编辑”菜单的“开始编辑”，目标为左侧当前选中的文件。首次准备完整编辑数据在后台进行，可取消；编辑期间请先停止编辑再切换目标文件。已应用的修改会保留在工作区，停止编辑不会丢弃这些修改。

- 顶部「地物」属性栏把「这条要素是什么地物」变成一行操作：下拉按几何分组列出水体、建筑物、林地、高速公路等预设（可敲字搜索），选中后自动补上该地物的固定标签（如水体 `natural=water`），并把绘制工具切到它支持的几何；下拉只列当前几何可用的地物。开始编辑后先选地物再画，草稿就直接带标签，不必再到标签表里手打键值。左侧色块显示该地物在地图上的配色（颜色仍由标签现算，不是预设写死的）；不想选地物时留下拉框空着（显示为「无」，色块变空心），或用「一般点 / 一般线 / 一般面」三条不带标签的兜底项。点画布空白处会把地物清回「无」——点空白就是「不打算改刚才那条要素了」，留着上一条的地物，下一次「应用」会把它的标签又写一遍。
- 右侧「编辑属性」只有一个「新建地物」按钮：几何由属性栏当前地物决定（水体就是面、河流就是线、泉就是点），点完直接进入绘制状态，画完应用后可以立刻再点它接着画下一条，不需要先点「取消」。属性栏还没选地物（「无」）时按地物推不出几何，点主按钮会直接弹出「新建点 / 新建线 / 新建区域」菜单让你挑；按钮右侧的小箭头任何时候都能直接指定几何，所以**面永远有入口**。地物与几何对不上时（比如选了河流却要画面）自动回落到「一般面」这类兜底地物，画之前还能在属性栏里换。
- 属性栏还带该地物的常用字段（名称、类型、层数、单向等），最多平铺 3 个，其余收进「更多…」；字段与右侧「原始标签（高级）」表双向一致，表里手工改键值也会回灌到字段。字段默认值（如高速公路的 `oneway=yes`）只在新建要素时套用，读取已有要素不会凭空补值；学校、医院等必填名称的地物在缺失时给提示并拒绝应用。换地物只清「值仍等于旧预设默认值」的固定键，用户改过的 `building=house` 会保留并在状态行提示，整步可撤销；属性栏的「应用」「取消」与右侧「应用到工作区」是同一个动作。
- 箭头点选要素后，在右侧“编辑属性”修改节点经纬度、路线/区域引用的节点 ID 和标签；已有关系及多面区域可编辑标签与成员表中的类型、ID、角色；也可输入类型与 OSM ID 后点击“读取”。OSM ID 不能通过属性表改写。
- “道路属性分析”和“拓扑检查”明细下方提供“编辑选中问题”按钮，直接读取对应节点或路径。缺失的名称、道路等级、单行标识可增加或修改 `name`、`highway`、`oneway` 标签；每个标签键只能出现一次，删除标签请删除整行。
- 新增节点可填写经纬度，或用左侧“节点工具”点击地图。新增路线/区域可填写现有节点 ID，或每行输入 `经度,纬度`。引用现有节点可保留与原路网的连接；坐标方式会创建新节点。
- 用“道路工具”或“区域工具”在地图连续点击放点；按 Enter 或右键完成草稿，Backspace 撤回最后一点，Esc 取消。中键拖动和滚轮缩放仍可用。右键画完的要素**立刻显示在画布上**（实线、带一点填充，左上角提示「尚未应用」），不必先点「应用」才看得见；点「应用」才写进工作区，点「取消」或停止编辑则把这条预览撤掉。区域至少三个不同顶点，会自动闭合并添加 `area=yes`；当前支持简单闭合路径区域，不创建带内环的多面关系。
- 编辑会话里提供快捷键与地图右键菜单：`Ctrl+Z` 撤销、`Ctrl+Y`（或 `Ctrl+Shift+Z`）重做、`Ctrl+X` 剪切、`Ctrl+C` 复制、`Ctrl+V` 粘贴、`Delete` 删除；在地图上右键会先选中鼠标下的要素，再列出这些动作以及放大、缩小、适应窗口。撤销/重做覆盖属性应用、粘贴与删除各一步，最多保留 64 步，停止编辑后清空。
- 删除支持节点、路径与关系：节点会从引用路径中摘掉（闭合路径保持闭合，会让路径失效或仍被关系引用时拒绝）；路径会连带清理只属于它且没有标签的节点，别的路径也在用的节点保留；关系只删自身。删除前有确认框，且可以用 `Ctrl+Z` 撤回。
- 复制得到的是标签与坐标快照：粘贴时新建要素和新节点，不与被复制的要素共用节点，因此不会“改一个动两个”；右键菜单里的“粘贴”落在鼠标处，`Ctrl+V` 按粘贴次数错位。关系暂不支持复制粘贴（成员与角色无法只靠坐标重建）。
- 无效坐标、重复标签键、不存在的节点引用不会应用。应用操作在后台重建地图，失败或取消时保留原有工作区数据；新要素自动分配未占用的负数 ID。移动节点后，引用它的路径和区域随之更新。
- 应用后旧检测结果失效；重新运行检查会使用编辑后的数据。导出仍以左侧勾选文件为准，可将多个文件合并为 `.osmx` 或 `.json`，包含已应用编辑。关闭或移除未导出的编辑会提示确认，原始源文件禁止覆盖。导出成功后“未导出”标记消失，但工作区数据仍保留。

大文件编辑需要保留完整数据，应用时会分配修改副本及新的地图几何；可用内存不足时操作可能失败，已有工作区数据不会被部分改写。尚未提供一键自动推断补写道路名称、等级、方向或自动连接/合并节点，应核实检测建议后人工修改。
