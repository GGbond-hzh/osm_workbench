# OSM 数据工作台（osm_workbench）

OSM 数据导入与处理工具。第一阶段：OSM XML 解析器，支持解析 node/way/relation，保存为自定义中间格式（.osmx），提供 GUI 与命令行两个可运行程序。

技术栈：Qt 6.5+ / C++17 / CMake / Qt Test，GUI 基于 QtWidgets（`QMainWindow` + 停靠面板，仿 merkaartor 的桌面 GIS 布局），目标平台 Windows 桌面。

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
│   ├── reports/                # 解析与质检测试报告
│   └── superpowers/            # 开发流程文档（规范与实现计划）
├── src/
│   ├── core/                   # 核心静态库 osm_core（仅依赖 QtCore + 可选 GEOS）
│   │   ├── data/               # 数据层：数据模型与几何
│   │   │   ├── feature/        #   要素模型：Feature / Fields / FeatureId
│   │   │   ├── geometry/       #   几何与坐标系：Geometry / CRS（GEOS 封装）
│   │   │   └── osm/            #   OSM 专用模型：OsmData / Node / Way / Relation
│   │   ├── io/                 # IO 层：数据进出边界
│   │   │   ├── parser/         #   OSM XML / PBF 解析器
│   │   │   ├── format/         #   .osmx 二进制读写 + JSON 导出
│   │   │   └── provider/       #   DataProvider 抽象族（规划中）
│   │   ├── algo/               # 算法层：对数据做计算
│   │   │   ├── stats/          #   统计：元素计数、标签分布
│   │   │   └── qa/             #   质检：拓扑检查（悬挂边 / 孤立节点 / 重复节点）
│   │   └── layer/              # 图层层：VectorLayer / EditBuffer（规划中）
│   ├── app/                    # GUI 程序 osm_workbench
│   └── cli/                    # 命令行程序 osm_cli
├── tests/                      # Qt Test 单元测试 + CLI 集成测试
├── data/
│   └── sample/                 # 小型样例 .osm（随仓库提交）
└── resources/                  # 翻译文件
```

后续子系统约定位置（暂未创建）：

| 子系统 | 位置 |
|--------|------|
| 数据清洗 | `src/core/algo/cleaner/` |
| 坐标转换/几何 | `src/core/data/geometry/`（已建，类逐步落地） |
| 标准化导出 | `src/core/io/format/` |
| PBF 解析 | `src/core/io/parser/pbf/`（已建） |
| 质量可视化仪表盘 | `src/app/` 内独立 view 类 |

## 构建与运行

仓库根目录提供了一组脚本，不写死任何机器路径：克隆后按自己的环境设置一次环境变量 `OSM_QT_ROOT`（指向你的 Qt 安装目录）即可，Visual Studio 位置由脚本自动探测，不用手动进 MSVC 环境、不用手填 Qt 路径：

```bat
scripts\build.bat                          :: 配置 + 构建 Debug（产物 build\ninja-debug\）
scripts\build.bat release                  :: 配置 + 构建 Release（build\ninja-release\，压测用）
scripts\run.bat                            :: 启动 GUI
scripts\run.bat data\sample\sample.osm     :: 启动并直接打开该文件
scripts\test.bat                           :: 构建 + 跑全部测试
build_cli.bat data\sample\sample.osm --stats   :: 构建 osm_cli 并立刻跑一遍
```

每个人的机器配置只靠一个环境变量。在「系统属性 → 环境变量」里设为用户变量（或在 shell 里 set，之后重开终端/编辑器）：

```bat
set OSM_QT_ROOT=D:\Qt\6.10.1\msvc2022_64
```

它会被三处共用：

- 脚本构建与运行：`scripts\env.bat`、`scripts\run.bat`；
- CMake 配置：顶层 `CMakeLists.txt` 在未显式传 `CMAKE_PREFIX_PATH` 时读取它（预设/Qt Creator 传入的 `CMAKE_PREFIX_PATH` 优先），因此 `CMakePresets.json` 不含绝对路径，谁的机器都能直接用；
- VS Code 调试：`launch.json` 用 `${env:OSM_QT_ROOT}` 拼 Qt 的 DLL 路径。

可选：`set VCVARS_DIR=<VS 安装目录>\VC\Auxiliary\Build` 覆盖 Visual Studio 的自动探测。装多个 Qt 版本时，把 `OSM_QT_ROOT` 指到你要用的那个；需要机器本地覆盖预设时可用 `CMakeUserPresets.json`（已加入 .gitignore）。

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
        [--topology] [--topology-csv out.csv]
```

- `<input>`：输入文件（.osm XML、.pbf 二进制或 .osmx 中间格式）
- `-o/--output <file>`：输出 .osmx 中间格式
- `--json <file>`：导出 JSON 调试文件
- `--stats`：打印统计（节点/路径/关系数、标签分布 Top20、耗时、峰值内存）
- `--topology`：拓扑检查（悬挂边 / 孤立节点 / 重复节点），打印摘要与每类前 30 条明细
- `--topology-csv <file>`：把完整问题清单写成 CSV（UTF-8 BOM，Excel 可直接打开）
- 退出码：0 成功 / 1 处理错误 / 2 参数错误

示例：

```bash
osm_cli data/sample/sample.osm -o out.osmx --json out.json --stats
osm_cli data/sample/topology_sample.osm --topology
osm_cli data/hubei260926/hubei-260926.osm.pbf --topology --topology-csv docs/reports/topology_hubei.csv
```

拓扑检查的口径（阈值、截断上限、真实数据结果）见 [docs/reports/topology_hubei.md](docs/reports/topology_hubei.md) 与 [docs/design/architecture-and-optimization.md](docs/design/architecture-and-optimization.md) 的「质检模块」一节。

## GUI

启动 `osm_workbench.exe`（也可直接 `osm_workbench.exe <文件>`，或把文件拖到窗口里）：选择 .osm/.pbf/.osmx 文件 → 按 `F5` 解析（后台线程，可取消）→ 右侧「概览」「标签分布」面板出数，「图层」面板在左侧。解析完成后点工具栏「导出…」，保存对话框里同时给出 OSMX 二进制中间格式与 JSON 调试文件两种过滤器，在对话框里选；已经知道自己要哪种格式时也可以走菜单「导出为 OSMX…」「导出为 JSON…」（后者快捷键 `Ctrl+E`）直接指定。导出在后台线程重新全量解析数据并写出（大文件会先弹确认提示；JSON 导出为流式写入，内存占用常量级）。

**拓扑检查**（作业2 第一条）：「工具 → 数据清洗与质检（作业2） → 悬挂边检测 / 孤立节点检测 / 重复节点检测」三条命令共用一个后台任务——为省内存，GUI 平时解析的是只计数的汇总数据（`OsmData::summaryOnly`），而拓扑检查必须拿到完整要素，所以首次点任一命令后台会完整读一遍源文件，并把三项都算完缓存起来（第二次起只是切标签页，不重新解析）。结果落在右侧「拓扑检查」面板：顶部摘要行（三类计数、扫描要素数、耗时），下面三个标签页表格，双击某行定位到画布（画布标出问题点位置），底部「导出清单…」导出与 CLI `--topology-csv` 完全相同的 CSV。切换文件或重新解析时结果自动清空。

界面为 QtWidgets 原生实现（`src/app/ui/`）：`QMainWindow` + 可停靠面板 + 中央地图画布占位，菜单栏/工具栏/停靠面板/状态栏齐备；布局、主题与最近文件经 `QSettings` 持久化，可用「视图 → 重置布局」还原。C++ 侧仍由 `AppController` 暴露状态与操作。

其余未实现的功能（第 2～4 次作业的其余清洗质检项、坐标转换、标准化导出、批量处理等）已按作业分组摆进「工具」菜单与绘制工具栏，点开会弹出规划说明（所属作业 / 计划算法 / 预期输出 / 依赖模块）；帮助菜单下的「功能路线图」以表格形式列出全部条目。这些按钮与菜单项都由 `src/app/ui/featurecatalog.cpp` 这一份功能目录生成，算法模块落地后改 `status` 并在 `registerHandlers()` 里接上处理器即可启用（拓扑检查这三条就是这么翻成「已实现」的）。

## 中间格式 .osmx

自定义二进制格式：magic "OSMX"(4B) + version(quint32, LittleEndian) + 分段存储（header → nodes → ways → relations）。详见 [docs/design/osm-parser-design.md](docs/design/osm-parser-design.md)。

## 测试数据

- `data/sample/sample.osm`：手工构造的小型样例，覆盖 node/way/relation/标签
- `data/sample/topology_sample.osm`：故意构造的拓扑样例，含 1 处确认断链、1 处待确认尽头路、1 个孤立节点、1 组重复节点、1 个合法 POI 节点，用于单元测试断言与界面演示
- 城市级测试数据从 [Geofabrik](https://download.geofabrik.de/asia/china.html) 下载，不入 git，测试结果记录于 `docs/reports/`
