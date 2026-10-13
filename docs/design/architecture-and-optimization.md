# OSM 数据工作台 —— 架构、实现与优化说明

- 文档日期：2026-10-10
- 对应代码版本：`main` 分支 `8742361`
- 适用范围：核心库 `osm_core`、GUI `osm_workbench`、命令行 `osm_cli`、测试工程
- 相关文档：[OSM 解析器设计文档](osm-parser-design.md)｜[解析器测试报告](../reports/parser-test-report.md)｜[UI 验证报告](../reports/ui-validation-report.md)｜[GUI 导出功能规范](../superpowers/specs/2026-09-28-gui-export-design.md)

---

## 1. 项目概览

### 1.1 目标与范围

本阶段（第一阶段）实现 OSM 数据导入与处理工具中的**解析子系统**：

- 解析 OSM XML（`.osm`）与 OSM PBF（`.pbf`）中的 node / way / relation 及标签；
- 提供自定义二进制中间格式 `.osmx`（读写双向）与 JSON 调试导出；
- 输出统计信息：元素计数、标签分布（Top 20）、解析耗时、峰值内存；
- 交付 GUI（QtWidgets）与命令行（CLI）两个可运行程序；
- 配套 Qt Test 单元测试与 CTest 集成测试，以及设计文档与测试报告。

数据清洗、质检、坐标转换、标准化导出、可视化仪表盘为后续子系统，目录占位与接口边界已预留。

### 1.2 技术栈

| 项目 | 选型 |
|------|------|
| 语言/标准 | C++17 |
| 框架 | Qt 6.10.1（Core / Widgets / LinguistTools / Test / ZlibPrivate） |
| 构建 | CMake（3.19+，`qt_standard_project_setup`）+ Ninja / MSVC 2022 |
| 测试 | Qt Test + CTest |
| 平台 | Windows 11 桌面 |

### 1.3 关键指标（摘要）

| 指标 | 要求 | 实测 |
|------|------|------|
| 10 万节点解析 | < 5 s | GUI 1.34 s ／ CLI 1.67 s（峰值内存 43.6 MB） |
| 省级 PBF（901 万节点）解析 | 可完成、内存不失控 | Debug 14.3 s ／ Release 4.5 s；峰值约 1.3–1.4 GB |
| 省级数据 JSON 导出 | 不 OOM | 流式写：峰值 1.39 GB（修复前 DOM 版 8.44 GB） |
| 省级数据拓扑检查（作业2） | 可完成、内存不失控 | 解析 + 三项检查 52.7 s、整轮 67.3 s、峰值 2.66 GB（Debug，含完整要素解析） |

---

## 2. 整体架构

### 2.1 分层设计

```
┌──────────────────────────┐   ┌──────────────────────────┐
│  osm_workbench (GUI)     │   │  osm_cli (命令行)         │
│  QtWidgets 界面 + 控制器/工作线程 │   │  QCommandLineParser       │
└───────────┬──────────────┘   └───────────┬──────────────┘
            │            （薄前端，仅依赖 QtCore + QtWidgets/ZlibPrivate）
            ▼                              ▼
┌──────────────────────────────────────────────────────────┐
│                osm_core（静态库，仅依赖 QtCore）            │
│  model/  数据模型（Node/Way/Relation/OsmData）             │
│  parser/ 解析器：OsmParser 接口 + XML + PBF                │
│  io/     中间格式 .osmx 读写 + 流式 JSON 导出               │
│  stats/  统计：元素计数、标签分布                            │
│  qa/     质检：拓扑检查（悬挂边 / 孤立节点 / 重复节点）        │
└──────────────────────────────────────────────────────────┘
```

核心原则：**全部业务逻辑沉淀在 `osm_core` 静态库中，GUI 与 CLI 只是薄前端。** 由此获得三个好处：

1. GUI 与 CLI 行为天然一致（同一份解析/写出/统计/质检代码），CLI 可以直接用于脚本化回归测试；
2. `osm_core` 只依赖 QtCore，可被无界面环境（测试、批处理）复用；
3. 后续子系统（清洗/坐标转换/标准化导出）按同样方式扩展进核心库，前端零改动——质检子系统（`src/core/qa/`，作业2）就是这么落地的，它的 CSV 写出同时被 CLI 与 GUI 复用，两边输出逐字节一致。

### 2.2 目录结构（逐目录说明）

```
osm_workbench/
├── CMakeLists.txt                 顶层构建：C++17、Qt 组件查找、聚合三个子目录 + 测试
├── docs/
│   ├── design/                    设计文档（本文档、解析器设计）
│   ├── reports/                   测试报告（解析器测试、UI 验证）
│   └── superpowers/               开发流程文档（规范 specs/ 与实现计划 plans/）
├── src/
│   ├── core/                      核心静态库 osm_core（见 2.3 数据流）
│   │   ├── model/                 数据模型：Tag/Node/Way/Relation/OsmData
│   │   ├── parser/                解析器接口与实现
│   │   │   └── pbf/               PBF 二进制解析（手写 protobuf + zlib）
│   │   ├── io/                    中间格式：.osmx 读写 + JSON 流式导出
│   │   ├── stats/                 统计计算
│   │   └── qa/                    质检：拓扑检查 + 问题清单 CSV 写出
│   ├── app/                       GUI 程序 osm_workbench
│   │   ├── ui/                    Widgets 界面：主窗口/主题/功能目录/停靠面板/自绘控件
│   │   └── parseworker · exportworker · topologyworker · tagcountmodel   控制器与后台工作线程
│   └── cli/                       命令行程序 osm_cli
├── tests/                         Qt Test 单元测试 + CTest 集成测试
├── data/sample/                   随仓库提交的小型样例（sample.osm、topology_sample.osm）
└── resources/                     翻译源文件（osm_workbench_zh_CN.ts）
```

各目录职责一句话总结：

| 目录 | 职责 |
|------|------|
| `src/core/model/` | 纯数据定义（值类型结构体 + 容器类 OsmData），无 IO、无解析逻辑 |
| `src/core/parser/` | 把 `.osm` / `.pbf` 字节流解析为 `OsmData`，统一接口 + 按扩展名的工厂 |
| `src/core/parser/pbf/` | PBF 专用：protobuf wire 解码、zlib 解压、delta 解码 |
| `src/core/io/` | `.osmx` 二进制格式读写（QDataStream）与 JSON 调试导出（流式） |
| `src/core/stats/` | 从 `OsmData` 计算 `OsmStats`（计数 + 标签分布排序） |
| `src/core/qa/` | 质检：在 `OsmData` 上做拓扑检查，产出 `TopologyReport` 并写出 CSV 清单 |
| `src/app/` | GUI：C++ 控制器/工作线程 + QtWidgets 界面（`ui/` 子目录） |
| `src/cli/` | 命令行入口，参数解析与统计/质检打印 |
| `tests/` | 6 个 Qt Test 程序 + 2 个 CLI 冒烟测试 |
| `data/sample/` | 覆盖 node/way/relation/标签/边界的迷你样例，外加故意构造的拓扑样例，供测试与演示 |
| `resources/` | 国际化 `.ts` 源（界面文本全部走 `tr()`；因源字符串本身即中文，428 条均标记为未翻译，运行时回退到源串） |

### 2.3 数据流

```
.osm(XML) ─┐
           ├─ OsmParser（工厂按扩展名选择实现）──▶ OsmData（内存模型）
.pbf(二进制)┘                                      │
                                                   ├─ OsmBinaryWriter ──▶ .osmx（中间格式，二进制）
                                                   ├─ OsmJsonExporter ──▶ .json（调试，流式文本）
                                                   ├─ computeStats() ───▶ OsmStats ──▶ GUI 展示 / CLI 打印
                                                   └─ checkTopology() ──▶ TopologyReport ─┬─▶ GUI 面板 + 画布标注
                                                                                          └─ writeIssueCsv() ──▶ .csv
.osmx ─── OsmBinaryReader ──▶ OsmData（不经过解析器）
```

`OsmData` 是唯一的中枢：解析器只“产出”它，写出器/统计/质检只“消费”它。`summaryOnly` 模式（见 3.3）是它唯一的行为开关，供 GUI 概览场景控制内存——质检**必须**拿到完整要素，遇到 `summaryOnly` 数据会直接报错返回（见 6.2）。

### 2.4 GUI 线程模型

```
主线程（GUI/事件循环）                     工作线程（QThread）
┌────────────────────────┐               ┌───────────────────────────┐
│ AppController          │◀──信号/槽────│ ParseWorker::run()        │
│  - 属性 progress/busy  │  (Queued)     │  - 打开文件                │
│  - 状态文本/标签模型     │               │  - OsmParser::parse(...)  │
│  - QThread 生命周期管理  │───原子标志───▶│  - summaryOnly=true       │
│                        │  cancel()     │  - 测峰值内存              │
└────────────────────────┘               └───────────────────────────┘
                                          导出同理：ExportWorker::run()
                                          （全量解析 + QSaveFile 写出）
                                          质检同理：TopologyWorker::run()
                                          （全量解析 + qa::checkTopology）
```

- 解析/导出全部在**后台线程**执行，GUI 不冻结，进度条实时更新，随时可取消；
- 取消采用 `std::atomic_bool`（无锁、跨线程直接读写安全），而不是跨线程信号——工作线程运行期间其事件循环并未启动，QueuedConnection 无法及时投递（代码注释中有说明）；
- worker 对象经 `moveToThread` 迁移，结束信号触发 `deleteLater()` 在**所属线程**销毁，避免跨线程销毁 QObject 的未定义行为（见第 12 章）。

### 2.5 构建目标

| 目标 | 类型 | 链接 | 说明 |
|------|------|------|------|
| `osm_core` | 静态库 | Qt6::Core、Qt6::ZlibPrivate | 全部核心逻辑 |
| `osm_workbench` | 可执行（WIN32） | osm_core、Qt6::Widgets、psapi、dwmapi | 中文翻译 `osm_workbench_zh_CN.qm` 编译进资源（前缀 `/i18n`）；`dwmapi` 用于深色标题栏 |
| `osm_cli` | 可执行 | osm_core、psapi | 控制台程序 |
| `tst_*` 6 个 | 可执行 | osm_core、Qt6::Test | 单元测试 |
| `cli_stats_smoke` | CTest 用例 | — | 用样例数据跑 CLI 并匹配关键输出 |
| `cli_topology_smoke` | CTest 用例 | — | 用拓扑样例跑 `--topology` 并匹配三类的计数行 |

---

## 3. 数据模型（`src/core/model/`）

### 3.1 结构体（`element.h`）

| 类型 | 字段 | 作用 |
|------|------|------|
| `Tag` | `key`、`value`（QString） | OSM 标签键值对；配套 `operator<<`/`operator>>` 供 QDataStream（.osmx）直接序列化 |
| `Node` | `id`（qint64）、`lat`、`lon`（double）、`tags`（QVector\<Tag\>） | 点要素；ID 用 64 位与 OSM 标准一致 |
| `Way` | `id`、`nodeIds`（QVector\<qint64\>）、`tags` | 路径；保存节点 ID 引用而非坐标副本，避免重复存储 |
| `RelationMember` | `type`（枚举 Node/Way/Relation）、`ref`、`role` | 关系成员；枚举与 `role` 字符串完整保留 |
| `Relation` | `id`、`members`（QVector\<RelationMember\>）、`tags` | 关系 |
| `Bounds` | `valid` + `minLat/minLon/maxLat/maxLon` | 数据地理范围。两个来源：文件自己声明的（XML 的 `<bounds>`、`.osmx` 头段）优先，没声明时由解析过程中累计的节点经纬度极值推出（见 3.2）；`valid` 区分“无范围信息”，只有整个文件一个节点都没有时才为 false |

设计要点：全部为**值语义结构体**（可拷贝、无裸指针、无继承），容器统一使用 Qt 隐式共享容器，天然规避悬垂指针与所有权歧义。

### 3.2 `OsmData`（`osmdata.h/.cpp`）—— 中枢容器

| 成员/函数 | 作用 |
|-----------|------|
| `QHash<qint64, Node> nodes` | 按 ID 索引的节点表，插入/查找均摊 O(1)，为后续“way→node 坐标还原、关系解析”提供快速引用 |
| `QHash<qint64, Way> ways` / `QHash<qint64, Relation> relations` | 同上 |
| `void clear()` | 清空全部容器与汇总字段、bounds、来源信息；两个解析器入口都先调用，**防止重复解析时旧数据累积**（内存防线之一） |
| `bool isEmpty()` | 两种模式各自的“空”判定（summaryOnly 看计数，否则看容器） |
| `void addNode/addWay/addRelation(...)` | 统一入库入口，内部按 `summaryOnly` 分叉：普通模式插入 QHash；汇总模式仅累加计数并按标签键计数 |
| `bool summaryOnly` | **内存模式开关**（见 3.3） |
| `summaryNodeCount` 等 3 个计数 + `QHash<QString,qint64> summaryTagKeyCounts` | 汇总模式下的“替代存储”：只保留统计所需的最小状态 |
| `Bounds bounds`、`Bounds nodeExtent` | 文件范围与“解析中累计的节点极值”。`addNode()` 在 `summaryOnly` 分叉**之前**顺手更新 `nodeExtent`——汇总模式下节点根本不入库，这是唯一还能取到经纬度的时机；解析末尾由 `finalizeBounds()` 合并：文件声明过 `bounds` 就用声明值（那是数据生产方的权威值，可能含边距），否则用 `nodeExtent` 兜底。PBF 就属于后者（HeaderBlock 被跳过），没有这一步，PBF 解析完的 `bounds` 恒为无效，画布上就没网格可画 |
| `QString sourceFile` | 元信息；解析器只拿到 `QIODevice`、不知道路径，因此由**调用方**回填：`ExportWorker` 与 `osm_cli` 各一处 |

### 3.3 `summaryOnly` 两态设计

| 模式 | 保留内容 | 内存量级 | 使用者 |
|------|----------|----------|--------|
| 普通（默认） | 全部要素（9M 节点数据约 1.3–1.4 GB） | O(要素数) | CLI、`.osmx`/JSON 导出、后续清洗/质检 |
| `summaryOnly` | 元素计数 + 标签键频次表 | O(不同标签键数)，与要素总量无关 | **GUI 概览导入**（只需计数与标签 Top 20） |

这是 GUI 能导入省级数据的关键：界面的概览面板只显示计数、耗时、内存和标签分布，不需要几何要素；把“是否需要全量模型”变成一个显式开关，比事后裁剪更简单可靠。

---

## 4. 解析层（`src/core/parser/`）

### 4.1 `OsmParser` 抽象接口（`osmparser.h`）

```cpp
virtual bool parse(QIODevice &in, OsmData &out, QString *error,
                   std::function<void(double)> progress = {},
                   std::atomic_bool *cancel = nullptr) = 0;
```

接口契约（GUI/CLI/导出三处调用方共同依赖）：

| 契约 | 约定 |
|------|------|
| 返回值 | `true` 成功；`false` 表示失败或取消，原因写入 `*error`（可空指针） |
| 输入 | 任意已打开的 `QIODevice`（文件、内存缓冲皆可），解析前内部先 `out.clear()` |
| 进度 | 回调参数 [0,1]，**成功结束时必定补报 1.0**；调用方无需处理“差一点到 100%” |
| 取消 | 每轮循环检查原子标志；置位后尽快返回 `false` 并置 `error` 为“解析已取消” |
| 错误 | 尽量携带定位信息（XML 为行/列号，PBF 为具体消息名） |

### 4.2 工厂 `OsmParser::createForPath`（`osmparser.cpp`）

按扩展名创建实现：`.osm` → `XmlOsmParser`，`.pbf` → `PbfOsmParser`（`.osm.pbf` 的 `suffix()` 同样是 `pbf`），其余返回 `nullptr` 由调用方提示“不支持”。新增格式（如 `.o5m`）只需在此加一个分支，所有调用方零改动。

> 注意：当前工厂未映射 `.xml` 扩展名（文件对话框列出了 `.xml`，选择后会得到“不支持”提示）。如需支持只需在工厂增加一条 `xml → XmlOsmParser` 分支。

### 4.3 `XmlOsmParser`（`xmlparser.cpp`）

**实现方式**：`QXmlStreamReader` 单遍流式扫描，**不构建文档树（无 DOM）**。

`parse()` 内部状态机：

1. 循环 `readNext()`，用 `Context { None, Node, Way, Relation }` 记录当前所处的元素上下文；
2. `StartElement` 分发：
   - `<bounds>` → 填充 `OsmData::bounds`（声明值，优先于推导值）；
   - `<node>` / `<way>` / `<relation>` → 切换上下文并解析 id（node 另有 lat/lon），缺失或非法立即报错（附行/列号）；
   - `<tag>` → 追加到当前上下文元素的 `tags`；
   - `<nd>` → way 的节点引用；`<member>` → relation 成员（type 字符串映射为枚举，非法值报错）；
   - 其余元素（`<osm>`、`<meta>`、`<note>` 等）忽略；
3. `EndElement` 时元素入库（`addNode/addWay/addRelation`）并复位上下文；
4. **进度**：以 `characterOffset()/is.size()` 计算，增量 ≥ 0.1% 才上报（节流），循环结束后显式补报 `1.0`——因为 `characterOffset` 按解码后字符计数，含多字节 UTF-8 时永远到不了字节总数（这是一处真实修复，见 11.2）；
5. **取消**：每轮循环开头检查原子标志；
6. **错误**：`QXmlStreamReader::hasError()` 触发时返回带行列号的错误信息。

### 4.4 `PbfOsmParser`（`parser/pbf/osmpbfparser.cpp`）

**实现方式**：不引入 protobuf 库，**手写 protobuf wire 格式解析**，解压复用 Qt 自带 zlib（`Qt6::ZlibPrivate`）。仅解析需要的字段，未知字段按 wire type 跳过——对格式演进天然兼容。

文件物理结构：

```
[4 字节大端 headerLen][BlobHeader][Blob]（重复）
BlobHeader{ type(1):string, datasize(3):int32 }
Blob      { raw(1) | zlib_data(3) + raw_size(2) | lzma/bzip2/lz4/zstd → 明确报错不支持 }
type == "OSMHeader" → 跳过；type == "OSMData" → 解析为 PrimitiveBlock
```

内部函数一览：

| 函数 | 作用 |
|------|------|
| `Cursor`（结构体） | 轻量游标：`readVarint`（base-128 变长整数）、`readTag`（拆 field number 与 wire type）、`readBytes`（length-delimited 字段）、`skip`（按 wire type 0/1/2/5 跳过） |
| `zigzagDecode` | sint64 解码：`(n >> 1) ^ -(n & 1)` |
| `parsePackedVarints` / `parsePackedSint64` | 解析 packed 重复字段（varint 序列 / zigzag 序列） |
| `zlibInflate` | 64 KB 分块 `inflate`，按 `raw_size` 预留容量，输出到 `QByteArray` |
| `parseBlobHeader` / `parseBlob` | 解析头部与数据块；识别 raw/zlib，其他压缩算法给出明确错误 |
| `parseStringTable` | 字符串表（块内所有 key/value/role 的字面量池） |
| `parseNode` | 普通节点：sint64 id、packed keys/vals 索引、lat/lon（`(offset + granularity × 值) / 1e9` 还原为度） |
| `parseDenseNodes` | 稠密节点（Geofabrik 数据主体）：id/lat/lon 均为 **delta 编码** 需前缀和还原；`keys_vals` 以 **0 分隔** 每个节点的标签序列 |
| `parseWay` | 路径：refs 为 packed sint64 delta，前缀和还原节点引用 |
| `parseRelation` | 关系：`roles_sid`（字符串表索引）、`memids`（delta）、`types`（0/1/2→node/way/relation） |
| `parsePrimitiveGroup` | 分组分发到 Node/DenseNodes/Way/Relation 四类字段（1–4） |
| `parsePrimitiveBlock` | 块级：字符串表、可重复的 group、`granularity`(17)、`lat_offset`(19)/`lon_offset`(20)，默认 granularity=100 |
| `PbfOsmParser::parse`（主循环） | 循环读取块头（长度上限 64 MB 防御性校验）→ 解压 → 按类型分发；进度用 `in.pos()/文件大小`；结束补报 1.0 |

正确性验证：湖北 PBF（55.7 MB）解析出 9,016,634 节点 / 588,281 路径 / 5,182 关系，与官方工具口径一致；导出 JSON 后按 `"id"` 字段计数 9,610,097 = 三元素总数，交叉验证通过。

---

## 5. IO 层（`src/core/io/`）

### 5.1 中间格式 `.osmx`

自定义二进制格式（`osmformat.h` 定义 `kMagic = 0x4F534D58`（"OSMX"）、`kVersion = 1`）：

| 偏移 | 内容 |
|------|------|
| 0 | magic 4 字节 `OSMX` |
| 4 | version（quint32，LittleEndian） |
| 8 | 头段：`sourceFile`、`bounds.valid`、[bounds 4×double] |
| … | `quint64` 节点数 + 逐节点 `id/lat/lon/tags` |
| … | `quint64` 路径数 + 逐路径 `id/nodeIds/tags` |
| … | `quint64` 关系数 + 逐关系 `id/members/tags` |

序列化基于 `QDataStream`（`Qt_6_5` 版本号 + LittleEndian），保证跨平台字节序与 Qt 版本行为稳定。

### 5.2 `OsmBinaryWriter` / `OsmBinaryReader`

| 类/函数 | 作用 |
|---------|------|
| `OsmBinaryWriter::write(QIODevice&, const OsmData&, QString*)` | 顺序写出头段与三段元素列表，末尾校验 `QDataStream::status()`，失败返回 false + 原因 |
| `OsmBinaryReader::read(QIODevice&, OsmData&, QString*, progress, cancel)` | 先校验 magic 与版本；再读入头段；三段逐元素读取并**逐个检查流状态**，损坏时错误信息精确到“第 N 个元素”；经 `add*` 入库，summaryOnly 模式下只统计不保留要素；进度按 pos/size 上报、每 1024 个元素检查取消 |

读取器是导出路径的一部分：当导出源本身就是 `.osmx` 时，`ExportWorker` 直接读它而不重新解析原始 XML/PBF（读 407 MB 二进制约 2 秒级）。

### 5.3 `OsmJsonExporter`（流式 JSON，`osmjsonexporter.cpp`）—— 一次关键性能重构的产物

**输出结构**（紧凑、无缩进）：

```json
{"source_file":"…","nodes":[{"id":…,"lat":…,"lon":…,"tags":[{"k":"…","v":"…"}]}],
 "ways":[{"id":…,"nds":[…],"tags":[…]}],
 "relations":[{"id":…,"members":[{"type":"way","ref":…,"role":"…"}],"tags":[…]}]}
```

内部实现要点：

| 组件 | 作用 |
|------|------|
| `JsonStream`（内部类） | 最小流式写出器：`put()` 累积到 256 KB 缓冲后刷盘；`beginObject/endObject/beginArray/endArray` 维护 **`QVector<bool> m_firstStack` 逗号状态机**（每层容器记录“是否还没写过元素”，`nextElement()` 决定是否输出逗号）；`key()` / `value(QString/qint64/double)` 三个重载 |
| `appendJsonString` | 字符串转义：QString 先转 UTF-8 再逐字节扫描——`"`、`\`、控制字符按 JSON 规则转义（`<0x20` 用 `\uXXXX`），**多字节 UTF-8 序列（≥0x80）与 ASCII 转义集不相交，可整字节透传**，无需按码点解析 |
| 数字格式化 | 整数 `QByteArray::number(qint64)`；double 用 `'g'` 15 位有效数字（双精度无损往返且自动去尾零） |
| `write()` 主函数 | 按 nodes → ways → relations 三段顺序写出；`writeTags` 辅助 lambda 复用标签数组序列化；**进度**：每 10000 个元素回调一次（节流），结束必达 1.0；**取消**：每 1000 个元素检查原子标志 |

两个关键决策：

1. **不用 QJsonDocument（DOM）**：DOM 会把全部字符串复制进 `QJsonObject/QJsonArray` 树，湖北数据实测峰值内存 8.44 GB、耗时 5 分钟；流式版本峰值 1.39 GB（≈解析本身的开销）、135 秒（Debug）。
2. **紧凑输出（无缩进）**：旧实现 `QJsonDocument::Indented` 的换行和缩进占掉 1.16 GB（1.93 GB → 767 MB，数据内容完全一致，已用 `"id"` 计数与首尾闭合校验确认）。

---

## 6. 统计与质检层（`src/core/stats/`、`src/core/qa/`）

### 6.1 统计层（`src/core/stats/`）

| 类型/函数 | 作用 |
|-----------|------|
| `TagCount` | 单行标签分布：`key` + `count` |
| `OsmStats` | 统计结果：节点/路径/关系计数 + `tagKeyCounts` 列表 |
| `computeStats(const OsmData&)` | 普通模式：遍历三个容器统计元素数与标签键频次；`summaryOnly` 模式：直接读取解析期累计的汇总字段。最后按 **count 降序、同 count 按 key 升序** 排序——固定次序保证 CLI 输出、单测断言、界面展示三者一致且可复现 |

复杂度：O(n) 遍历 + O(k log k) 排序（k 为不同标签键数，远小于 n）。

### 6.2 质检层（`src/core/qa/`，作业2 新增）

**定位**：核心库的第四个模块，与 `stats/` 平级——同样只“消费” `OsmData`、只依赖 QtCore，因此 CLI 与 GUI 用的是同一份算法与同一份 CSV 写出实现。

| 类型/函数 | 作用 |
|-----------|------|
| `IssueType` | `DanglingEdge` / `IsolatedNode` / `DuplicateNode` 三类问题 |
| `TopologyIssue` | 单条问题：类型、主要素 id、关联 id 列表、报告坐标、人读说明、`confirmed`（仅悬挂边用） |
| `TopologyOptions` | 三项开关、重复节点阈值 `0.5 m`、悬挂边邻域半径 `15 m`、明细上限 `20000` |
| `TopologyReport` | 三类问题的明细 + **全量计数**（明细截断时计数仍真实）+ 扫描要素数 + 耗时 + `truncated` + `error` |
| `checkTopology(data, options, progress, cancel)` | 三段式进度回调、原子标志取消 |
| `writeIssueCsv(report, QIODevice&)` | UTF-8 BOM 的 CSV 清单，CLI 与面板「导出清单…」共用 |

**三个算法的口径与复杂度**：

| 检查 | 口径 | 复杂度 |
|------|------|--------|
| 悬挂边 | 统计每个节点被路径引用的次数（反向索引），度为 1 的端点即悬挂端点；排除闭合路径与不足 2 节点的路径；**按路径出一条**（两端都悬也只记一条） | O(总节点引用数)，一次遍历 |
| 悬挂边·二级判定 | 悬挂端点半径 15 m 内存在**其他道路**的线段 → 确认断链；否则待确认（合法尽头路）。邻域查询走「按半径分格 + 3×3 邻格」的网格索引 | 朴素实现是「端点 × 全量线段」的 O(n²)，网格索引后为 O(端点数) |
| 孤立节点 | 既不被任何路径引用、也不被任何关系的 `member type=node` 引用，且自身无标签。**比作业文档口径严格一处**：把关系引用也算进去，否则被 `route`/`boundary` 引用的节点会被误报 | O(路径节点引用数 + 节点数) |
| 重复节点 | 坐标量化到 1e-6°（约 0.1 m）分格（**用 `floor` 量化**，负坐标下 `int()` 截断会算错格），同格 + 8 邻格内做精确距离比较，再用**并查集**把近似关系聚合成组（保证 A≈B、B≈C 时三者同组） | 近似 O(n) |

**两条硬约束**：

1. **`summaryOnly` 数据直接拒绝**：GUI 常驻的内存模型只计数不含几何，若放行会静默返回「零问题」。函数开头即检查并置 `error` 返回，GUI 侧的 `TopologyWorker` 再强制 `summaryOnly = false` 全量解析一次，双保险。
2. **计数全量、明细截断**：`maxIssuesPerType` 只限制清单里存多少条明细，四个计数变量无条件累加。省级数据上这个差别很关键——湖北 PBF 实测 78652 处问题，而清单上限 20000。

**真实数据实测**（湖北 PBF，55.7 MB，Debug 构建）：解析 + 三项检查 52.7 s、整轮 67.3 s、峰值内存 2.66 GB；悬挂边 75022 条（确认断链 28958）、孤立节点 10 个、重复节点 3620 组。完整分析见 [docs/reports/topology_hubei.md](../reports/topology_hubei.md)。

---

## 7. 应用层：GUI（`src/app/`）

界面为 **QtWidgets 原生实现**（曾有一版 Qt Quick/QML 实现，已整体废弃并删除 `src/app/qml/`）。选型理由是布局与主题的直接可控：`QMainWindow` + `QDockWidget` 天然给出仿 merkaartor 的桌面 GIS 布局，且 `QPalette` 能一次传播到包括原生对话框在内的所有顶层窗口，深色主题不必逐个控件补救。

界面代码全部在 `src/app/ui/`，非 GUI 的控制器与工作线程留在 `src/app/` 根目录（`tests/CMakeLists.txt` 直接编译 `exportworker.cpp`，路径不能动）。

### 7.1 `main.cpp`

- 创建 `QApplication`（不再是 `QGuiApplication`），`qRegisterMetaType<std::shared_ptr<osm::OsmData>>`——**跨线程信号传递共享指针必须注册元类型**；
- **`app.setStyle(QStyleFactory::create("Fusion"))` 必须早于任何控件创建**：Windows 默认的 `windowsvista` 样式把控件颜色写死在样式里，`QPalette` 不生效，深色主题会退化成「深色背景 + 系统浅色控件」；
- `setOrganizationName` / `setApplicationName` 必须早于任何 `QSettings` 使用，否则设置会落到错误的注册表位置；
- 加载 `:/i18n/` 翻译（按系统语言择优）；
- 应用持久化主题：`ThemeManager::instance().applyCurrent()`——先把默认主题铺到 `QApplication`，主窗口读到持久化模式后如有不同会再应用一次；
- 构造 `AppController` 与 `MainWindow`，`window.show()`；
- `QCommandLineParser` 接受一个可选的位置参数（文件路径），转给 `MainWindow::openFileFromCommandLine()`——支持文件关联与脚本化冒烟测试。**只设当前文件、不自动解析**，避免双击大文件时程序一启动就卡住。

### 7.2 `AppController` —— 界面与 C++ 的唯一桥

| 分类 | 成员 | 作用 |
|------|------|------|
| 属性 | `progress` / `busy` / `filePath` / `statsText` / `tagModel` / `fileSizeBytes` | 界面绑定的状态；`fileSizeBytes` 供大文件导出确认 |
| | `nodeCount` / `wayCount` / `relationCount` / `lastElapsedMs` / `lastPeakMemoryBytes` / `hasStats` | **结构化 getter**，供概览、解析信息、图层、地图画布直接取值 |
| | `boundsValid` / `bounds()` | 数据地理范围；只要解析到过节点就有效（PBF 靠节点极值推导），仅空数据时为 false |
| 信号 | `statsChanged` / `boundsChanged` | 与 `statsText` 并存：一处改动、多视图各自刷新 |
| 可调用 | `setFileUrl(QUrl)` | 文件对话框/拖放回传，本地路径转换后记录大小 |
| | `parse()` | 创建 `ParseWorker` + `QThread`，接线信号后启动线程 |
| | `cancel()` | 对两个 worker 置原子取消标志（跨线程直调安全） |
| | `exportTo(QUrl)` | 创建 `ExportWorker` + 线程，启动全量导出 |
| | `runTopology()` / `cancelTopology()` | 创建 `TopologyWorker` + 线程，后台全量解析并算完三项检查；已有缓存时**不重算**，只让界面切标签页 |
| | `hasTopologyReport()` / `topologyReport()` / `topologySummaryText()` | 质检报告缓存与摘要文本（缓存随换文件/重新解析/清空失效） |
| 信号 | `topologyFinished(double elapsedMs)` / `topologyFailed(QString)` | 驱动面板刷新、画布标注与事件日志 |
| 槽 | `onProgress/onParseFinished/onParseFailed` | 解析收尾：拼装概览文本（5 项含内存）、填充标签 Top 20 模型、复位忙碌态 |
| | `onExportProgress/onExportFinished/onExportFailed` | 导出收尾与线程回收 |
| | `onTopologyFinished/onTopologyFailed` | 质检收尾与线程回收 |
| 线程 | `finishThread()` / `finishExportThread()` | `quit()+wait()` 回收线程；worker 交由 `finished/failed → deleteLater()` **在其所属线程销毁**（修复过一版跨线程 delete 引发的隐患，见 11.3） |

### 7.3 `ParseWorker`（`parseworker.h/.cpp`）

`run()` 流程：

1. 打开源文件；`.osmx` 直接走 OsmBinaryReader（与导出侧一致），其余按扩展名经工厂创建解析器；
2. **`data->summaryOnly = true`**（界面只需要概览与标签分布）；
3. 记录解析前基线工作集（`GetProcessMemoryInfo`，psapi），执行 `parse()`，进度回调转成 `progressChanged(int)` 信号；
4. 结束后计算**净峰值内存**（峰值 − 基线，防负数），与数据、耗时一起 `finished(data, elapsedMs, netPeakBytes)` 发回主线程。

### 7.4 `ExportWorker`（`exportworker.h/.cpp`）

`run()` 流程（导出 = 一次完整的“读取源 → 写出目标”）：

1. 启动前检查取消标志；
2. 读源：后缀 `.osmx` 走 `OsmBinaryReader`（不重解析）；否则 `createForPath` **全量解析**（`summaryOnly` 默认 false），进度/取消透传；
3. 解析成功后设置 `data->sourceFile`（必须先于写出、后于解析——解析入口会 `clear()`）；
4. 按**输出后缀**选择写出器（`.osmx` / `.json`），统一用 `QSaveFile` **原子写**：先写临时文件，成功才 `commit()` 重命名，失败不留半截文件；
5. 取消统一归一化为“导出已取消”；成功发 `exportFinished(path, elapsedMs)`，`data` 随 `run()` 返回释放（GB 级内存归还系统）。

**为什么导出要重新解析？** GUI 导入用 `summaryOnly`，内存恒定但模型不含几何要素；若让 GUI 常驻全量模型（省级约 1.4 GB），普通查看场景代价过高。因此采用“导出时重新全量解析”的方案（GUI 导出规范中的方案 A）：用一次可等待的计算时间换取常驻内存恒定，Release 版这次解析约 4.5 秒。

### 7.4.1 `TopologyWorker`（`topologyworker.h/.cpp`，作业2）

与 `ExportWorker` 同构（`QObject` + `run()`/`cancel()` 槽 + `std::atomic_bool`），差别只在“产出物”：打开文件 → 按扩展名选 reader/parser（与 CLI、导出同一套判定）→ **强制 `summaryOnly = false`** → `qa::checkTopology(...)`，把 `TopologyReport` 发回主线程，`OsmData` 随 `run()` 返回即释放。

**为什么点一条命令要把三项都算完？** GUI 为省内存平时只解析汇总数据，所以任一检查都必须完整解析一遍源文件；既然这一遍的代价已经付了（省级 14 s + 1.4 GB），顺手把三项都算完并缓存到“文件被切换”为止最划算。于是三个菜单命令退化成三个入口：有缓存就切面板的标签页（不闪进度条、不重解析），没缓存才起 worker。报告缓存放在 `AppController`，换文件、重新解析、清空时集中失效——否则会拿旧文件的问题点去标新文件。

### 7.5 `TagCountModel`

`QAbstractTableModel` 子类（界面从 QML 的 `ListView` 换成 `QTableView` 后由 list 改为 table）：`columnCount()` 返回 2，`headerData()` 给「标签键 / 出现次数」两列表头，`data()` 处理 `DisplayRole`（绘制与排序都要用），另外保留 `KeyRole`/`CountRole` 两个自定义角色；`setRows()` 以 `beginResetModel/endResetModel` 原子替换全部行（Top 20 小列表，无需增量更新）。

> 列数、表头与 `DisplayRole` 必须显式实现：`QAbstractTableModel` 基类默认只有 1 列且不处理 `DisplayRole`，直接挂 `QTableView` 会得到一列空白，看起来像「模型没数据」。

`TagBarDelegate : QStyledItemDelegate` 只挂在第 1 列，按 `count / maxCount` 画比例条（`maxCount` 取第 0 行——模型已按 count 降序），颜色按 `row % 3` 轮换强调色/蓝/绿，右侧叠千分位计数。

### 7.6 QtWidgets 界面组成

```
src/app/ui/
├── mainwindow.{h,cpp}          菜单栏/工具栏/停靠面板/中央画布/状态栏/拖放/QSettings
├── featurecatalog.{h,cpp}      ★ 功能目录（唯一数据源，见 7.7）
├── plannedfeaturedialog.{h,cpp} 规划说明对话框（未实现功能的落点）
├── theme.{h,cpp}               Theme 结构体：语义色 + 明暗两套
├── thememanager.{h,cpp}        单例：buildPalette / buildStyleSheet / apply + themeChanged
├── formatutils.h               字节/计数/耗时/经纬度格式化（各面板共用同一口径）
├── icons.{h,cpp}               内置矢量图标（QPainter 画，不依赖外部资源）
├── widgets/
│   ├── mapcanvaswidget.{h,cpp}   中央画布：经纬度网格 + 范围矩形 + 三种状态
│   ├── statcardwidget.{h,cpp}    统计卡片（标题小字 → 数值大字着色 → 注释行）
│   └── tagbardelegate.{h,cpp}    标签比例条委托
└── docks/
    ├── overviewdock.{h,cpp}        概览（数据源 + 2×2 统计卡片 + 解析结果）
    ├── tagdistributiondock.{h,cpp} 标签分布 Top 20
    ├── propertiesdock.{h,cpp}      解析信息（文件名/路径/格式/大小/计数/耗时/内存/范围）
    ├── eventlogdock.{h,cpp}        事件日志（+ eventlogmodel）
    ├── layersdock.{h,cpp}          图层（可勾选，左停靠）
    ├── topologydock.{h,cpp}        拓扑检查结果面板（+ topologyissuemodel）
    └── roadmapdock.{h,cpp}         功能路线图（三列表格，默认隐藏）
```

**布局**：左停靠 = 图层；右停靠 = 概览/标签分布/解析信息/事件日志/拓扑检查/功能路线图（`tabifyDockWidget` 堆叠，首项置顶）；中央 = 地图画布；另有文件、视图、绘制三条工具栏。仿 merkaartor：绘制工具栏竖排在左侧，用 `ToolButtonTextUnderIcon`。

**质检结果面板**（`topologydock` + `topologyissuemodel`）：`QStackedWidget` 切空态/内容态；内容 = 摘要行（三类计数 + 扫描要素数 + 耗时 + 截断提示）+ 三个标签页表格 + 「导出清单…」。模型是 `QAbstractTableModel`，工具提示与「待确认」的弱化前景色走 `ToolTipRole`/`ForegroundRole`（不写自定义委托，视图重绘即随主题取色）。双击某行发 `issueActivated(lon, lat, label)` → 主窗口转给画布定位。

> 列宽全部定量分配（id 56、坐标 84、末列吃剩余宽度），不留 `ResizeToContents` 的列。右侧六个面板堆叠的标签页份额本来就窄（约 340 逻辑像素），`ResizeToContents` 一旦按「10, 11, 12」这类 id 列表或「114.320000」这类坐标撑宽，被挤出可视区的恰好是每类问题最该看的那一列；反过来，末列只有约 6 个汉字宽，所以判定词用「确认 / 疑似」两字短词，完整语义挂表头 tooltip。这两条约束是同一枚硬币的两面，改列宽策略时要一起考虑。

**状态栏**：自绘状态圆点（绿/黄/红，忙碌时带光晕）+ 状态文本 + 进度条 + 右端当前文件名（等宽、中间省略）。

**地图画布的三态**（`mapcanvaswidget`）：`m_hasData` 与 `m_hasBounds` 是两个独立标志，因此有三种状态——未加载数据 / 已加载但无范围 / 已加载且有范围。前两者不能合并：范围仍然可能取不到（文件里一个节点都没有、或后续只加载了不含节点的数据），若把「已加载无范围」也画成「尚未加载数据」，用户会以为解析失败。无范围态会列出已解析的要素计数，证明数据确实读进来了。

**画布上的问题点标注**（作业2）：`setIssueMarkers(QVector<IssueMarker>)` 接收问题点（经纬度 + 类型 + 是否确认），在 `paintEvent` 里于网格之后按 `toPixel()` 换算绘制，颜色按类型取自主题（确认悬挂边=红、待确认=橙、孤立节点=蓝、重复节点=紫）。画布本身仍是无几何渲染的占位实现，标注是它第一次承载真实数据。

**持久化**：`QSettings` 存 `saveGeometry`/`saveState`（带版本号）、主题模式、最近文件列表。**每个停靠面板与工具栏都必须有唯一 `objectName`**，否则 `saveState`/`restoreState` 静默失效。「视图 → 重置布局」清空布局项并还原默认停靠宽度。

> 默认停靠宽度必须在 `showEvent` 里延到事件循环下一轮（`QTimer::singleShot(0, …)`）再 `resizeDocks()`：构造函数里窗口尚未完成首次布局，此时设置的宽度会被随后的尺寸分配冲掉。恢复过布局（`restoreState` 成功）时则跳过，以免覆盖用户保存的布局。

### 7.6.1 主题系统：QPalette 为主 + 定向 QSS 为辅

`ThemeManager` 单例把 17 个语义色映射到 `QPalette` 角色（`Window→bg1, Base→bg2, AlternateBase→bg3, Text→text0, Highlight→accent, PlaceholderText→text3, ToolTipBase→bg3 …`），`qApp->setPalette()` **自动传播**到所有已存在与新建的顶层窗口，原生对话框也一并受控。QSS 只补 `QPalette` 表达不了的扁平外观：停靠面板标题栏、`QTabBar::tab`、工具栏 hover、菜单栏/菜单、状态栏顶边、表头，以及**深色模式下的 `QToolTip`**（不样式化会是白底黑字反色）。

**硬规则**：禁止在控件里写死颜色或调用局部 `setStyleSheet()`——局部样式表不会被全局主题切换覆盖，切到浅色后那段文字仍是深色主题的颜色。需要单独上色时改 `QPalette` 并连 `themeChanged` 重新应用。

**自绘控件不会随 `setPalette` 重绘**，`MapCanvasWidget`、两个 delegate、状态圆点、`StatCardWidget` 都必须显式 `connect(themeChanged, this, qOverload<>(&QWidget::update))`。

**Windows 标题栏**：`DWMWA_USE_IMMERSIVE_DARK_MODE`(20，回退 19) 只设深色标志还不够——系统开启「标题栏显示主题色」时标题栏会顶着一条亮蓝，与深色界面割裂。需再用 `DWMWA_CAPTION_COLOR`(35) / `DWMWA_TEXT_COLOR`(36) 指定底色与文字色，颜色是 COLORREF `0x00BBGGRR`。

### 7.6.2 中文字面量的现实约束

Qt 官方翻译包（`qtbase_zh_CN.qm`）并非每个 Qt 安装都附带（本机 `C:\Qt\6.10.1\msvc2022_64` 就没有 `translations/` 目录），因此 `QDialogButtonBox::Close`、`QMessageBox::Ok` 这类标准按钮会显示成英文。项目因此**统一自建按钮并写死中文文案**（`mainwindow.cpp` 的 `uiText()`/`showNotice()`/`askConfirm()`，`plannedfeaturedialog.cpp` 的「关闭」按钮），行为与主题都不依赖 Qt 翻译是否安装。

也正因如此，本项目把中文直接写在 `tr()` 里：`resources/osm_workbench_zh_CN.ts` 会收集到全部 364 条但全部标记为未翻译，运行时回退到源字符串（即中文）。这条管线是为将来增加第二语言预留的，当前语言下不产生任何可见差异。

### 7.7 ★ 功能目录：单一数据源驱动全部界面

第 2～4 次作业的功能要求「按钮先摆出来」，做法是把功能清单抽成一份静态数据（作业2 的拓扑检查三条已由 `Planned` 翻成 `Implemented`，但目录机制不变）：

```cpp
struct FeatureSpec {
    QString       id;              // 稳定标识，如 "file.open" / "job2.topology.dangling"
    QString       title;           // 显示名
    QString       toolbarText;     // 工具栏短标签（留空则沿用 title）
    QString       menuPath;        // "工具/数据清洗与质检"；"" = 仅工具栏
    QKeySequence  shortcut;
    FeatureStatus status;          // Implemented / Planned
    FeatureJob    job;             // None / Job2CleanQa / Job3GeoExport / Job4Toolkit
    QString       summary;         // 一句话说明
    QString       algorithm;       // 计划算法描述（规划对话框正文）
    QString       expectedOutput;  // 预期输出
    QStringList   dependencies;    // ["src/core/qa", "osm::qa"]
    QString       toolbarGroup;    // "file" | "draw" | "view"
    int           order;           // 同一父路径下排序
};
```

`FeatureCatalog::all()` 返回的 `QVector<FeatureSpec>` 是**唯一真相**：菜单树、工具栏、路线图面板、规划对话框全部从它渲染，不存在第二份清单。

**每个功能只建一个 `QAction`**（存进 `m_actions[id]`），菜单与工具栏 `addAction` 同一对象，启用/勾选状态天然同步；全部连到同一个槽，用 `action->setData(id)` 带出标识：

```cpp
void MainWindow::triggerFeature(const QString &id) {
    const FeatureSpec *s = FeatureCatalog::find(id);
    if (!s) return;
    if (s->status == FeatureStatus::Implemented) {
        auto it = m_handlers.find(id);
        if (it != m_handlers.end()) (*it)();
        else qWarning() << "已标记实现但未注册处理器:" << id;   // 运行时防御
    } else {
        PlannedFeatureDialog dlg(*s, this);
        dlg.exec();
    }
}
```

- `status` 是权威判定；已实现项在 `registerHandlers()` 里一次性登记 `std::function`，避免巨型 `switch`；
- **计划项永远可点**（需求要求），工具提示前缀 `[计划 · 作业N]`，`enabled` 不受 `ctrl->busy` 影响；
- **导出的两条入口共用一个槽**：工具栏的「导出…」是 `file.export.choose`（`menuPath` 为空 = 只进工具栏），点击时以空 format 调 `actExport()`——保存对话框里同时列出 OSMX 与 JSON，格式由用户在对话框里挑；菜单里的「导出为 OSMX…」「导出为 JSON…」则带上 format 直接指定，少一次选择。不论哪条路，最终写哪种格式都以**输出文件后缀**为准（用户敲的后缀 > 对话框选中的过滤器 > 默认后缀），与 `ExportWorker` 按后缀分派的口径一致；
- **扩展方式**：新增功能 = 往表里加一条 + 改 `status` + 在 `registerHandlers()` 加一行，菜单/工具栏/路线图/对话框自动跟上，界面代码不用动。
- **一次实战验证**（作业2）：拓扑检查落地时只改了三条 `FeatureSpec` 的 `status`/`algorithm`/`dependencies`，再在 `registerHandlers()` 里加三行 `actTopology("dangling"|"isolated"|"duplicate")`。菜单里的规划对话框（点开变执行）、路线图面板的状态列、「未实现」提示语全部自动跟随，界面布局代码一行没动。若只改 `status` 而忘了登记处理器，`triggerFeature()` 会 `qWarning` 把问题喊出来。

`RoadmapDock` 用三列表格（功能/状态/依赖模块）按作业分组列出全部条目，双击弹同一个 `PlannedFeatureDialog`——证明单一数据源可多视图复用。

### 7.8 一次典型交互（导入 → 解析 → 导出）

```
用户选择文件 ─▶ loadFile ─▶ filePath/fileSizeBytes 更新（数据源面板显示名称与格式）
按 F5 ─▶ ctrl.parse ─▶ ParseWorker(后台) ──progressChanged──▶ 进度条
                                     │
                    statsChanged ─▶ 概览数值 + 标签模型 + 图层计数 + 画布计数
                    boundsChanged ─▶ 画布（有范围画网格，无范围走「已加载无范围」态）
                    parseFinished ─▶ 状态"解析完成" + 事件日志 + 概览面板置顶
点「导出…」 ─▶ (>10MB 先确认) ─▶ 保存对话框（OSMX / JSON 二选一） ─▶ ctrl.exportTo
                                     │
                         ExportWorker(后台，重新全量解析 + QSaveFile 原子写出)
                                     │
                        exportFinished(path, 耗时) ─▶ 事件日志"导出完成（耗时 x.x s）"
```

**关于内存数字的口径**：界面「概览/解析信息」显示的**解析内存**是 `ParseWorker` 算出的净增量（解析后进程峰值工作集 − 解析前基线），而 CLI `--stats` 的**峰值内存**是进程整体的 `PeakWorkingSetSize`（含 Qt/GUI 启动开销，通常数 MB 起）。两者本就不同量级，对照数据时不要当成同一个指标。

---

## 8. 应用层：CLI（`src/cli/main.cpp`）

| 项 | 说明 |
|----|------|
| 用法 | `osm_cli <input.osm|input.pbf|input.osmx> [-o out.osmx] [--json out.json] [--stats] [--topology] [--topology-csv out.csv]` |
| 参数 | `QCommandLineParser`；`-o/--output` 写 .osmx；`--json` 写 JSON；`--stats` 打印统计；`--topology` 拓扑检查；`--topology-csv` 写问题清单 |
| 控制台 | Windows 下先 `SetConsoleOutputCP(CP_UTF8)`，避免中文乱码 |
| 统计输出 | 节点数/路径数/关系数、标签分布 Top 20、`处理耗时`（**仅解析段**，写文件不计入）、`峰值内存`（`PROCESS_MEMORY_COUNTERS::PeakWorkingSetSize`） |
| 质检输出 | 三类问题计数（含确认/待确认拆分）、每类前 30 条明细、扫描要素数、检查耗时、截断提示，格式对齐 `printStats`（同一份 `QTextStream &out` + 中文标签） |
| 退出码 | 0 成功 / 1 处理错误 / 2 参数错误 |
| 写出 | 与 GUI 相同：`QSaveFile` 原子写，`.osmx` 用 `OsmBinaryWriter`、`.json` 用流式 `OsmJsonExporter`；CSV 清单由 `qa::writeIssueCsv` 直写 `QFile`（无中间态，失败即报错） |

CLI 是回归测试的天然载体：`cli_stats_smoke` 用样例数据检查关键统计输出、`cli_topology_smoke` 检查拓扑检查的三类计数行；性能压测也直接跑 CLI（见第 11、13 章）。

---

## 9. 测试体系（`tests/`）

| 测试 | 覆盖点 |
|------|--------|
| `tst_model` | 默认空、插入/查找、`clear()` 复位、bounds 默认无效、**范围推导四态**（节点极值推出 / 声明值优先 / `summaryOnly` 下也累计 / `clear()` 一并复位） |
| `tst_xmlparser` | 正常文档、空文档、损坏 XML 报错、缺 lat/lon 报错、bounds 解析、**无 `<bounds>` 时按节点极值推导范围**、取消生效、**进度必达 100%** |
| `tst_io` | .osmx 往返无损、空数据往返、坏 magic/坏版本拒绝、汇总模式读取（只计数与标签频次、不保留要素）、读取进度必达 100%、读取取消、JSON 含全部元素（按 id 查找，不依赖 QHash 迭代顺序）、JSON 进度必达 100%、JSON 取消生效 |
| `tst_stats` | 计数、空数据零值、按 count 降序、同 count 按 key 升序、**summaryOnly 与全量模式统计结果等价** |
| `tst_exportworker` | osm→osmx / osm→json / osmx→osmx / osmx→json 往返、源缺失报错、输出目录不存在报错、取消文案、导出进度必达 100（CMake 注入 `SAMPLE_OSM_PATH`） |
| `tst_topology` | 三类检查各自的正例/反例、闭合路径与单节点路径不算悬挂、**附近有路判确认/附近无路判待确认**、重复节点的阈值边界与**链式聚合**（A≈B≈C 同组）、`summaryOnly` 被拒、取消、进度三段必达 100 |
| `cli_stats_smoke`（CTest） | 跑真实 CLI 并正则匹配 “节点数: 4;路径数: 1;关系数: 1;highway: 3” |
| `cli_topology_smoke`（CTest） | 用 `topology_sample.osm` 跑 `--topology`，匹配“悬挂边 2（其中确认断链 1）”等三行计数 |

流程上采用测试先行：每个功能先写失败测试，再实现到通过；测试同时充当接口契约的执行文档。测试环境注意点：本机 Qt Test 无控制台输出时可用 `-o 结果文件,txt` 查看结果。

---

## 10. 关键设计决策与理由（汇总）

| 决策 | 理由 | 收益 |
|------|------|------|
| 单遍流式解析（XML 用 QXmlStreamReader，PBF 逐块） | DOM 把整个文件展开进内存，城市级即不可用 | 解析内存 ≈ 模型本身，无额外峰值 |
| 核心库与前端分离（`osm_core`） | 逻辑只写一遍 | GUI/CLI/测试行为一致，可脚本化回归 |
| 统一解析器接口（进度/取消/错误三件套） | 三种调用场景（GUI 线程、CLI、导出线程）需求相同 | 前端无需理解格式差异 |
| 自定义 `.osmx` 二进制格式 | 后续子系统之间的稳定交换格式 | 比 XML 小一个量级、读取快；比 PBF 简单可控 |
| `summaryOnly` 内存模式 | GUI 概览不需要几何要素 | 省级数据 GUI 导入内存与要素量解耦 |
| 导出“重新解析”而非 GUI 常驻全量 | 常驻 1.4 GB 对查看场景不可接受 | GUI 常驻内存恒定；代价仅为可等待的一次解析 |
| `QSaveFile` 原子写 | 大文件写出时间长、可能取消/失败 | 失败/取消绝不留半截文件 |
| 原子取消标志（非跨线程信号） | 工作线程运行期事件循环未启动 | 取消即时、无死锁、无生命周期依赖 |
| 流式 JSON（无 DOM、紧凑） | 8.4 GB 峰值会拖垮机器 | 峰值 1.39 GB、文件缩小 60% |
| 质检必须完整数据，`summaryOnly` 直接拒绝 | 放行会静默返回“零问题”，比报错更危险 | 错误可预期、可测试；GUI 侧再强制全量解析双保险 |
| 质检一次解析算完三项并缓存 | 三个命令各自解析 = 三倍 IO 与内存峰值 | 切换检查项不再闪进度条，代价只是首次多算两项 |
| 问题按“路径/组”聚合上报，而不是逐端点/逐节点 | 同一问题重复计数会让报告自相矛盾 | 四项计数口径一致；重复节点组数与节点数分开给 |

---

## 11. 实际优化与改进步骤（时间线）

> 每一节：**问题 → 根因 → 措施 → 实测**。

### 11.1 阶段一：从零到可用（2026-09-15）

按测试先行的顺序落地：数据模型 → XML 流式解析器 → `.osmx`/JSON → 统计 → CLI → GUI 后台解析 → 文档。
实测（10 万节点、8.3 MB）：GUI 1.34 s、CLI 1.67 s、峰值 43.6 MB——第一阶段“10 万节点 < 5 秒”指标一次达标（详见 UI 验证报告）。

### 11.2 修复：进度条永远差一点到 100%

- **问题**：XML 解析进度条永远不会到达 100%。
- **根因**：进度按 `QXmlStreamReader::characterOffset()` 计算，它统计的是**解码后的字符数**；文件含多字节 UTF-8 时字符数小于字节数。
- **措施**：解析成功结束时显式补报 `progress(1.0)`，并把这条约定写进接口契约（两个解析器、JSON 导出器一致执行）。
- **验证**：`tst_xmlparser::reportsProgressToCompletion`、`tst_io::jsonReportsProgressToCompletion` 断言末次回调等于 1.0。

### 11.3 修复：跨线程销毁 QObject

- **问题/根因**：`finishThread()` 在 GUI 线程直接 `delete` 属于工作线程的 worker 对象——跨线程销毁 QObject 属未定义行为，可能在后续操作或退出时崩溃。
- **措施**：worker 一律经 `finished/failed → deleteLater()` 在**所属线程**销毁；`QThread` 由 `quit()+wait()` 回收。代码注释中保留了对该问题的说明。

### 11.4 `summaryOnly`：让 GUI 能导入大文件（`e11c64b`，09-21）

- **问题**：GUI 导入城市级文件时内存随要素数线性增长，多次导入后居高不下。
- **措施**：引入 `summaryOnly` 模式——解析期只累计计数与标签键频次，不保留要素容器；GUI 的 `ParseWorker` 固定开启。统计函数同步支持两种模式且结果等价（`tst_stats::summaryOnlyKeepsEquivalentStats` 验证）。

### 11.5 支持 PBF（`12d4a8a`，09-21）

- **问题**：Geofabrik 分发的城市/省级数据几乎都是 `.pbf`，仅支持 XML 无法处理真实数据。
- **措施**：手写 protobuf wire 解码 + 复用 Qt 自带 zlib（不引入第三方库），实现 Blob 解压、字符串表、普通节点与**稠密节点（delta 编码）**、路径、关系全链路；未知字段按 wire type 跳过。
- **验证**：湖北 PBF（55.7 MB）解析出 9,016,634 / 588,281 / 5,182，与官方口径一致。

### 11.6 部署问题：CLI“不支持 PBF”的真实原因

- **现象**：CLI 报“不支持 .pbf”，但代码已支持。
- **根因**：桌面发布目录中是**旧版本 exe**（PBF 支持之前构建），且 Debug/Release 运行库混用（Debug exe 需要 `Qt6Cored.dll`）。
- **措施**：统一用 Release 配置重新构建并 `windeployqt` 部署，清理旧文件。
- **教训**：程序行为异常时先确认“跑的是哪个构建”；发布流程必须固定为 Release。

### 11.7 JSON 导出流式化（`2afe797`，09-28）——最大的一次性能修复

- **问题**：GUI 导出省级 JSON“耗时很久没有结果”（约 5 分钟，无写入进度，疑似卡死）。
- **根因**：① 旧实现用 `QJsonDocument` 构建整棵 DOM，再 `Indented` 输出——湖北数据 DOM 峰值 **8.44 GB**，系统换页导致雪崩式变慢；② 写出阶段没有进度回调，界面“看起来死了”。
- **措施**（见 5.3）：重写为 `JsonStream` 流式写出器（256 KB 缓冲、逗号状态机）；紧凑输出；解析与写入两阶段都上报进度、都可取消。修复过程中还发现并修正了标签数组前多写逗号导致 JSON 非法（`"tags":,[`）的缺陷。
- **实测（Debug，湖北 901 万节点）**：

| 指标 | 修复前（DOM） | 修复后（流式） |
|------|---------------|----------------|
| 导出总耗时 | 305 s | 135 s |
| 峰值内存 | 8438 MB | 1386 MB |
| 产物大小 | 1.93 GB（含缩进） | 767 MB（紧凑） |

- **正确性**：产物 `"id"` 字段计数 9,610,097 = 901万+58.8万+5182，首尾闭合校验通过。

### 11.8 GUI 导出功能完整化（`ed054e8`…`90012b7`，09-28）

- `ExportWorker`：后台线程全量解析 + 按后缀写 `.osmx`/`.json` + QSaveFile 原子写 + 统一取消文案；
- `AppController::exportTo` + `fileSizeBytes`；QML 导出按钮、保存对话框（过滤器决定格式）、>100 MB 导出前确认弹窗、事件日志反馈；
- 配套 8 个 `tst_exportworker` 用例。

### 11.9 Debug 与 Release 的量化对比（2026-10-10）

此前所有压测都在 **Debug 构建** 上进行（这是“慢”的一个重要来源）。本次补充 Release 构建（`build-release/`）后同机同数据对比：

| 操作（湖北 PBF，901 万节点） | Debug | Release | 倍率 |
|------------------------------|-------|---------|------|
| 纯解析 | 14.3 s | 4.5 s | 3.2× |
| 解析 + 写 `.osmx`（407 MB） | 28 s（wall） | 8 s（wall） | 3.5× |
| 解析 + 写 JSON（767 MB） | 135 s（wall） | 16 s（wall） | 8.4× |

结论：**发布/日常使用应使用 Release 构建**；解析 CPU 密集部分约 3 倍差距，文本序列化（逐字节转义拼接）在无优化下差距更大。同一份导出的产物字节完全一致（767,421,295 B / 407,085,841 B），排除功能差异。

### 11.10 作业2 第一条：拓扑检查落地（2026-10-14）

从「功能目录里三条 `Planned`」到「可用的质检模块 + CLI + 界面」的完整过程，也是本架构第一次按预期方式向外扩展：

1. **核心算法**（`src/core/qa/topologycheck.{h,cpp}`）：三项检查各自一次遍历，网格索引 + 并查集保证近似线性；`summaryOnly` 数据直接拒绝。
2. **CLI 先跑通**：`--topology` / `--topology-csv`。先在故意构造的 `topology_sample.osm` 上核对确切数字，再上湖北 PBF——这一步暴露出「明细量级远超预期」（7.5 万条悬挂边），于是把上限定成 20000 并**把全量计数与明细彻底分开**，否则报告里的数字会跟着清单长度走。
3. **后台线程 + 缓存**：`TopologyWorker` 与 `ExportWorker` 同构；`AppController` 缓存报告，三个菜单命令退化成「切标签页」。
4. **界面**：面板三标签页 + 画布问题点标注 + 事件日志 + 目录翻状态。列宽与文字长度在约 340 逻辑像素的停靠宽度里反复调（六个面板共享同一块停靠区，区域最小宽度取各面板最大值，抬高一个等于抬高全体），最终定成「定宽 id/坐标列 + 末列吃剩余宽度 + 短判定词 + 表头 tooltip」。
5. **验证**：`tst_topology` 14 个用例 + `cli_topology_smoke`；界面用 UI Automation 驱动鼠标点击菜单并读取控件矩形，逐项核对三个标签页、画布定位、CSV 导出（Excel 打开中文不乱码）。

---

## 12. 内存管理与防泄漏

### 12.1 所有权规则（贯穿全项目的约定）

1. **值语义优先**：模型/中间结构全部为可拷贝值类型，容器使用 Qt 隐式共享容器，无 `new` 出来的裸指针在业务层流转；
2. **跨线程共享数据用 `std::shared_ptr<OsmData>`**（已注册元类型），引用计数归零自动释放，不存在“谁负责 delete”的歧义；
3. **QObject 的销毁遵循线程归属**：worker 经 `moveToThread` 迁移后，只通过 `deleteLater()` 在所属线程销毁；`QThread` 由 `quit()+wait()` 回收后 `deleteLater()`；
4. **底层资源用栈对象 RAII**：`QFile`/`QSaveFile`/`QBuffer` 全部为栈局部变量，析构即释放；`QSaveFile` 未 `commit()` 析构时自动丢弃临时文件。

### 12.2 逐项机制与针对性问题

| 机制 | 解决的泄漏/生命周期问题 |
|------|--------------------------|
| `OsmData::clear()`（解析/读取入口统一调用） | 重复解析同一进程时旧数据累积不释放 |
| `std::shared_ptr<OsmData>` + worker 在 `run()` 返回时释放 data | 导出路径的 GB 级模型在任务结束后归还系统，不被 worker 长期持有 |
| `finished/failed → deleteLater()`（在所属线程） | 跨线程 delete 的未定义行为；worker 泄漏 |
| `finishThread()/finishExportThread()` + 析构函数调用 | 应用退出时线程与对象的兜底回收 |
| `QSaveFile` 原子写 | 失败/取消时半截文件；同时其析构会清理未提交的临时文件 |
| `JsonStream` 256 KB 缓冲 + `flush()` 后 `clear()` | 流式写出期间缓冲不无界增长（常量内存） |
| `summaryOnly` | GUI 常驻内存与要素总量解耦，避免“看完不关窗口就占着 1.4 GB” |
| `std::atomic_bool` 取消标志 | 取消路径不引入额外对象/连接，无生命周期依赖，无信号队列积压 |
| 错误一律“返回 false + error 字符串”（不抛异常） | 不存在异常导致的资源未释放路径；错误可预期、可测试 |
| `out.clear()` 后才开始写入 | 解析失败时不会把半截数据留在模型里被下游误用 |

### 12.3 大文件内存策略（三档）

| 场景 | 策略 | 量级 |
|------|------|------|
| GUI 导入（概览） | `summaryOnly`：只留计数与标签键表 | MB 级，与要素量无关 |
| 全量解析（CLI/导出/后续子系统） | 全量 QiHash 模型 | 湖北 901 万节点 ≈ 1.33–1.39 GB（设计估算 1.5–3 GB 内） |
| JSON 写出 | 流式 + 紧凑 | 常量缓冲 + 复用模型，导出峰值≈解析峰值 |

### 12.4 验证手段

- **峰值内存内置到产品输出**：CLI 的 `--stats` 与 GUI 概览都打印“峰值内存/解析内存占用”（基于 psapi 的 `PeakWorkingSetSize`，GUI 显示净增量=峰值−基线），每次性能测试天然带内存断言；
- 单元测试覆盖：`clear()` 复位、坏 magic/坏版本拒绝、取消路径、`summaryOnly` 与全量统计等价；
- 大规模实测前后对比（11.7 表格）确认无内存回涨。

### 12.5 已知边界

- 全量模式（CLI/导出）本身需要容纳全部要素，这是设计取舍（见 10 章）；超大区域建议先 `.osmx` 落盘再处理；
- `QSaveFile` 在进程被强杀时会遗留 `目标名.XXXXXX` 临时文件（例如曾出现的 `D:\test.json.vZmLQd`，0 字节）——属预期行为，手动删除即可；正常失败/取消路径不会残留。

---

## 13. 性能达标情况

### 13.1 指标与实测

**第一阶段指标：解析 10 万节点 < 5 秒。**

| 数据 | 规模 | 构建 | 解析耗时 | 峰值内存 |
|------|------|------|----------|----------|
| 样例 | 4 节点 | Debug | < 1 ms | 14.5 MB（进程基线） |
| 合成数据 | 10 万节点 / 0.5 万路径 / 8.3 MB | Debug | GUI 1.34 s ／ CLI 1.67 s | 43.6 MB |
| 湖北 PBF | 901 万节点 / 58.8 万路径 / 55.7 MB | Debug | 14.3 s | ≈1.39 GB |
| 湖北 PBF | 同上 | Release | **4.5 s** | ≈1.33 GB |
| 湖北 PBF + 拓扑检查 | 901 万节点 / 58.9 万路径 / 5.2 千关系 | Debug | 解析 + 三项检查 52.7 s（整轮含写 CSV 67.3 s） | 2.66 GB |

按节点量线性外推，Release 版 10 万节点约 0.05 s 量级；指标有充足余量。拓扑检查比纯解析多出的约 38 s 主要花在 7.5 万个悬挂端点的邻域查询与 3620 组重复节点的并查集聚合上（Debug 构建）。

### 13.1.1 作业2 质检的时间/内存去向

| 阶段 | 说明 |
|------|------|
| 解析（全量） | ≈14 s / ≈1.4 GB，与 CLI 既有压测一致 |
| 悬挂边 | 一次遍历建「节点 → 引用次数」反向索引；随后 7.5 万个悬挂端点各查一次 3×3 邻格 |
| 孤立节点 | 一次遍历 902 万节点 |
| 重复节点 | 一次遍历建网格 + 并查集聚合，3620 组 |
| 峰值 2.66 GB | 比纯解析高约 1.2 GB：反向索引 + 线段网格 + 问题清单同时驻留；`segments`/`segmentGrid` 在悬挂边阶段结束即 `clear()+squeeze()`，避免与重复节点的分桶叠加峰值 |

### 13.2 复杂度分析（为什么能做到）

- **解析 O(n)**：XML 为单遍字符流扫描；PBF 为按块解压 + packed/delta 解码，每元素常数次操作；入库 QHash 均摊 O(1)；
- **统计 O(n)**：三容器各遍历一次；排序 O(k log k)，k 为标签键数（≪ n）；
- **写出 O(n)**：`.osmx` 顺序流式；JSON 为常量缓冲流式，单遍完成；
- **内存 O(模型)**：无 DOM、无中间副本；JSON 路径不复制字符串树；GUI 路径进一步降为 O(标签键数)；
- **质检 O(n)～O(n log n)**：三类检查各为一次遍历；唯一的性能敏感点是悬挂边的邻域查询，走网格分桶后为 O(端点数)，朴素实现会退化为 O(端点数 × 线段数)（见 6.2）。

### 13.3 优化手段与收益汇总

| 手段 | 收益（实测） |
|------|--------------|
| 流式解析替代 DOM | 解析期无额外峰值；城市级即可用 |
| `summaryOnly` | GUI 常驻内存与要素量解耦（省级从 GB 级降到 MB 级） |
| 流式 JSON 替代 QJsonDocument | 峰值 8438 MB → 1386 MB；耗时 305 s → 135 s（Debug） |
| 紧凑 JSON 替代缩进输出 | 产物 1.93 GB → 767 MB（-60%） |
| 进度节流（0.1%/万元素） | 回调次数下降数个量级，GUI 事件循环不被淹没 |
| 取消原子标志 | 取消即时生效，解析/写出两条路径一致 |
| Release 构建 | 解析 3.2×、JSON 导出 8.4× 提速（10-10 量化） |
| `QSaveFile` 原子写 | 大文件失败/取消不留半截产物 |
| 悬挂边邻域查询用网格分桶（3×3 邻格） | 复杂度从 O(端点 × 线段) 降到 O(端点)；湖北 7.5 万端点在 Debug 下秒级完成，朴素实现不可行 |
| 重复节点用 `floor` 量化 + 8 邻格 + 并查集 | 既不漏报边界点，也不把链式重复拆成多组；近似 O(n) |
| 质检「计数全量 + 明细截断」 | 省级 78652 处问题只留 20000 条明细，内存与 CSV 体积可控，而报告里的计数仍然真实 |

---

## 14. 后续演进方向

| 方向 | 说明 |
|------|------|
| 清洗 / 坐标转换 / 标准化导出 | 按约定目录（`core/cleaner`、`core/geo`、`core/exporter`）扩展，复用 `OsmData` 与解析接口（`core/qa` 已在作业2 落地） |
| 质检的后续项 | 交互式修复（删除重复节点、吸附悬挂端点）、更多检查（自相交、重复元素）、阈值可在界面上调 |
| 紧凑存储（SoA） | 坐标/ID 分离数组，进一步降低全量模式内存；适用于 1 亿节点级 |
| 索引延迟构建 | 解析先落 `.osmx`，按需加载/索引 |
| 数据质量仪表盘 | GUI 增加独立 view 与图表（当前 Top 20 条形图为轻量实现） |
| `.xml` 扩展名映射 | 工厂加一条分支即可（见 4.2 注） |
| 发布流程固化 | 脚本化 Release 构建 + `windeployqt` 部署，避免再次出现 11.6 类问题 |

---

## 附：维护者速查

```bash
# 构建（需 VS 环境 + Qt bin 在 PATH）
cmake -S . -B build && cmake --build build        # Debug（开发用）
cmake --build build-release --config Release      # Release（发布/性能测试用）

# 测试
ctest --test-dir build --output-on-failure

# CLI 自检（样例）
build/osm_cli data/sample/sample.osm --stats
# 质检自检（样例：期望悬挂边 2 / 孤立节点 1 / 重复节点 1 组）
build/osm_cli data/sample/topology_sample.osm --topology
# 性能压测（省级 PBF）
build-release/Release/osm_cli <file.pbf> -o out.osmx --stats
# 省级质检（同时导出 CSV 清单）
build-release/Release/osm_cli <file.pbf> --topology --topology-csv docs/reports/topology_hubei.csv
```
