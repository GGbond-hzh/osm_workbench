# OSM 数据处理工具 — 项目结构与解析器子项目设计规范

- 日期：2026-09-15
- 状态：已评审通过
- 技术栈：Qt 6.5+ / C++17 / CMake（纯桌面应用，Windows）

## 1. 背景与总任务

开发一个完整的 OSM 数据导入与处理工具，支持 OSM 数据解析、清洗、质检、坐标转换、标准化导出，提供图形化界面和数据质量可视化仪表盘。最终交付一个可独立运行的桌面数据处理工具。

总任务按子任务推进，当前第一个子任务为 **OSM 数据解析器**：

- 实现 OSM XML 格式解析器（node / way / relation）
- PBF 二进制格式解析（可选加分项）
- 解析结果保存为自定义中间格式
- 简单 GUI：选择文件 → 解析 → 显示统计信息（节点数/路径数/关系数/标签分布）

产出物：解析器源代码（C++）、可运行程序（命令行 + 简单 GUI）、解析测试报告（城市数据，记录解析时间与内存占用）、设计文档（数据结构、解析流程、性能分析）。

## 2. 已确认的决策

| 决策点 | 结论 |
|--------|------|
| 设计范围 | 按总任务设计完整目录约定，但只实际创建解析器所需文件，不建空目录占位 |
| 交付形态 | 纯桌面应用（Qt6 Widgets），不做网页端 |
| PBF 支持 | 预留解析器接口位置，后置实现（届时引入 protobuf/zlib） |
| 中间格式 | 自定义紧凑二进制为主 + JSON 导出（调试用） |
| 结构方案 | 方案 A：核心静态库 osm_core + GUI/CLI 双薄前端 |

## 3. 目录结构

★ 为本次实际创建；其余为后续子系统的约定位置（写入文档，不建空目录）。

```
osm_workbench/
├── CMakeLists.txt                    ★ 顶层构建配置
├── README.md                         ★ 项目说明 + 目录约定说明
├── .gitignore                        （已有，补充 data/ 大文件忽略规则）
├── docs/
│   ├── design/                       ★ 设计文档（解析器设计文档 = 任务产出物）
│   └── reports/                      ★ 测试报告（解析时间/内存 = 任务产出物）
├── src/
│   ├── core/                         ★ 静态库 osm_core —— 仅依赖 QtCore，不碰 Widgets
│   │   ├── CMakeLists.txt
│   │   ├── model/                    ★ 数据模型：Node / Way / Relation / OsmData
│   │   ├── parser/                   ★ 解析器接口 + XML 实现（pbf/ 为后续约定位置）
│   │   ├── io/                       ★ 中间格式：二进制读写 + JSON 导出
│   │   └── stats/                    ★ 统计：节点/路径/关系数、标签分布
│   ├── app/                          ★ GUI 程序（现有 mainwindow.* 迁入）
│   │   ├── CMakeLists.txt
│   │   ├── main.cpp
│   │   └── mainwindow.h/.cpp/.ui
│   └── cli/                          ★ 命令行程序
│       ├── CMakeLists.txt
│       └── main.cpp
├── tests/                            ★ Qt Test 单元测试
│   ├── CMakeLists.txt
│   ├── tst_xmlparser.cpp
│   ├── tst_io.cpp
│   └── tst_stats.cpp
├── data/
│   └── sample/                       ★ 小型 .osm 样例数据（可入库，供测试）
├── resources/                        ★ qrc 资源 + 翻译文件（osm_workbench_zh_CN.ts 迁入）
└── third_party/                      （PBF 阶段引入 protobuf/zlib 时使用，暂不创建）
```

### 后续子系统约定位置

| 子系统 | 位置 |
|--------|------|
| 数据清洗 | `src/core/cleaner/` |
| 质检 | `src/core/qa/` |
| 坐标转换/几何 | `src/core/geo/` |
| 标准化导出 | `src/core/exporter/` |
| PBF 解析 | `src/core/parser/pbf/` |
| 质量可视化仪表盘 | `src/app/` 内独立 view 类 |

## 4. 命名约定

- 核心库统一命名空间 `osm`；后续子系统用子命名空间（`osm::cleaner`、`osm::qa` 等）
- 文件名小写（`xmlparser.h`），类名 PascalCase（`XmlOsmParser`）
- 解析器统一走 `OsmParser` 抽象接口，按文件扩展名自动识别 XML/PBF
- 界面与核心解耦：core 不包含任何 Widgets 头文件

## 5. 核心库设计

### 5.1 数据模型（src/core/model/）

```cpp
struct Tag       { QString key; QString value; };              // OSM 标签
struct Node      { qint64 id; double lat, lon; QVector<Tag> tags; };
struct Way       { qint64 id; QVector<qint64> nodeIds; QVector<Tag> tags; };
struct RelationMember { enum class Type { Node, Way, Relation }; qint64 ref; QString role; };
struct Relation  { qint64 id; QVector<RelationMember> members; QVector<Tag> tags; };

class OsmData {                                                // 解析结果容器
    QHash<qint64, Node> nodes;
    QHash<qint64, Way> ways;
    QHash<qint64, Relation> relations;
    // + bounds（文件元信息）、来源文件信息
};
```

- ID 用 `qint64`（OSM 标准 64 位）；QHash 提供 O(1) 查找，后续清洗/质检直接依赖此模型
- 城市级数据（几十万~上千万节点）直接放内存；设计文档中记录内存估算与后续紧凑化方向

### 5.2 解析器接口（src/core/parser/）

```cpp
class OsmParser {                                    // 抽象基类 = PBF 预留位
public:
    virtual ~OsmParser();
    virtual bool parse(QIODevice &in, OsmData &out, QString *error,
                       std::function<void(double progress)> progress = {},
                       std::atomic_bool *cancel = nullptr) = 0;
    static std::unique_ptr<OsmParser> createForPath(const QString &path);  // 按扩展名选 XML/PBF
};
class XmlOsmParser : public OsmParser { /* QXmlStreamReader 流式解析 */ };
```

- **流式解析**：QXmlStreamReader 边读边构建，不整读 DOM——内存占用的关键决策
- 进度回调供 GUI 进度条/CLI 显示；`cancel` 原子标志支持 GUI 中途取消
- PBF 后置：新增 `PbfOsmParser` 实现同一接口即可，调用方零改动

### 5.3 中间格式（src/core/io/）

- **二进制（主格式，扩展名 `.osmx`）**：QDataStream 序列化；格式 = magic(4字节) + version + 分段存储（header → nodes → ways → relations）；reader 校验 magic/version 后读取
- **JSON 导出（调试用）**：QJsonDocument 全量导出，用于人工检查和二次处理
- 读写对称：`OsmBinaryReader` / `OsmBinaryWriter` / `OsmJsonExporter`

### 5.4 数据流

```
.osm(XML) ──XmlOsmParser──▶ OsmData(内存) ──OsmBinaryWriter──▶ .osmx(中间格式)
                                    │
                                    ├──OsmJsonExporter──▶ .json(调试)
                                    └──computeStats()──▶ OsmStats ──▶ GUI展示 / CLI打印
```

### 5.5 错误处理

- 解析失败：返回 `false` + 带行号/位置的错误信息；GUI 弹窗、CLI 输出 stderr 并以非零码退出
- 中间格式损坏：reader 校验 magic/version 失败即报错
- 大文件解析期间：GUI 侧在后台线程运行（QThread），主线程只收进度信号

## 6. 构建与测试

### 6.1 CMake 目标（4 个）

| 目标 | 类型 | 依赖 | 说明 |
|------|------|------|------|
| `osm_core` | 静态库 | Qt6::Core | 核心逻辑，不依赖 Widgets，可独立测试 |
| `osm_workbench` | GUI 可执行 | osm_core + Qt6::Widgets | 现有主程序迁入 src/app/ |
| `osm_cli` | 命令行可执行 | osm_core + Qt6::Core | 任务产出物要求的 CLI |
| `tst_*` | 测试 | osm_core + Qt6::Test | CTest 集成 |

- C++17；`enable_testing()` + `BUILD_TESTING` 开关
- 翻译文件（`qt_add_translations`）归属 GUI 目标
- 顶层 CMakeLists 负责 `add_subdirectory`，各子目录 CMakeLists 只声明自己的目标

### 6.2 CLI 接口（第一阶段）

```
osm_cli <input.osm> -o out.osmx          # 解析并保存中间格式
        [--json out.json]                 # 同时导出 JSON
        [--stats]                         # 打印统计：节点/路径/关系数、标签分布Top20、耗时、峰值内存
```

- 耗时 + 峰值内存（Windows `PROCESS_MEMORY_COUNTERS`）内置在 `--stats` 输出——支撑"解析测试报告"产出物
- 退出码约定：0 成功 / 1 解析错误 / 2 参数错误

### 6.3 测试策略

- **单元测试**（Qt Test）：`tst_xmlparser`（含错误 XML 用例）、`tst_io`（二进制 roundtrip：写→读→比对）、`tst_stats`（标签分布计数）
- 标签分布 Top20：CLI 与 GUI 均展示标签键（key）按出现次数降序的前 20 项
- **样例数据**：`data/sample/` 手工构造小型 .osm（覆盖 node/way/relation/嵌套标签），随仓库提交
- **城市级数据**：不入 git；测试时用真实城市提取数据跑 CLI，结果记入 `docs/reports/`

### 6.4 GUI 设计（第一阶段）

- 迁移现有 MainWindow 到 src/app/
- 界面流程：文件选择（QFileDialog，按扩展名识别格式）→ 解析按钮 → 后台线程解析（进度条 + 可取消）→ 结果页
- 结果页：概览（节点/路径/关系计数）+ 标签分布表（按键计数降序，可排序）；仪表盘在质检子任务阶段再引入

## 7. 交付物落点

| 任务产出物 | 落点 |
|------------|------|
| 解析器源代码 | `src/core/` |
| 可运行程序 | `osm_workbench`（GUI）+ `osm_cli`（命令行） |
| 解析测试报告 | `docs/reports/parser-test-report.md` |
| 设计文档 | `docs/design/osm-parser-design.md` |

## 8. 范围边界（第一阶段非目标）

- PBF 解析实现（仅预留接口）
- 数据清洗、质检、坐标转换、标准化导出（仅约定目录位置）
- 质量可视化仪表盘（第一阶段仅统计表）
- 网页端交付
