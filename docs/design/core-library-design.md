# core 通用 GIS 库设计文档（feature / geometry / provider / layer）

> 本文档记录 QGIS 为蓝本的地图可视化与要素编辑软件的 `core` 库设计：分层、
> 关键决策、约定与已实现类的偏离记录。随实现推进持续更新（2026-10-15 起）。

## 1. 背景与目标

- 目标形态：QGIS 式的地图可视化 + 要素编辑软件；技术栈 C++17 / Qt 6 / CMake / PostgreSQL+PostGIS / GEOS / PROJ。
- 分层：`core`（无 GUI）→ `gui`（地图画布与工具）→ `app`（组装与插件）。数据源一律经 `DataProvider` 接口接入，core 不感知具体来源。
- 与现有 osm_workbench 的关系：本库是通用 GIS 数据模型（QGIS 风格），与现有
  `src/core` 下的 OSM 专用代码（data/osm、io/parser、io/format、algo/stats、
  algo/qa，`osm::` 命名空间）并存于同一 `osm_core` 静态库中，命名空间为 `core::`。

## 2. 设计原则（必须严格遵守）

1. **零 GUI 依赖**：`core` 只链接 QtCore、QtGui（仅 QPainter/QImage/QColor 等无窗口类）、GEOS、PROJ，绝不依赖 QtWidgets 或 QtQuick。
2. **接口抽象**：数据源通过 `DataProvider` 抽象，`core` 不出现任何 PostGIS、OGR、Shapefile 等具体实现的名字。
3. **值语义与深拷贝**：`Feature`、`Geometry`、`Fields` 等数据对象采用值语义，拷贝即深拷贝。
4. **延迟加载**：大数据集读取通过 `FeatureIterator` 流式返回，禁止一次性全量加载。
5. **RAII**：GEOS 几何、PROJ 上下文、数据库连接等底层资源一律 RAII 封装，禁止裸 `new`/`delete` 暴露给调用方。
6. **错误处理**：不用异常做常规错误通道（Qt 生态惯例），返回值 + `lastError()` 模式，与 QGIS 一致。
7. **命名规范**：类名 PascalCase，成员变量 `m` 前缀，方法 camelCase；`QgsFeature` 风格简化为 `Feature` + `core::` 命名空间。
8. **Q_OBJECT 与信号槽**：`DataProvider`、`VectorLayer` 等继承 QObject；纯数据类（`Feature`/`Geometry`/`Fields`）不继承，保证可拷贝、可入容器。

## 3. 目录结构与依赖方向

```
src/core/
├── data/       数据层：数据模型与几何
│   ├── feature/      FeatureId / Field / Fields / Feature（值语义要素模型）
│   ├── geometry/     WkbType / Geometry / CoordinateReferenceSystem /
│   │                 CoordinateTransform / SpatialIndex
│   └── osm/          OsmData / Node / Way / Relation（OSM 专用模型）
├── io/         IO 层：数据进出边界
│   ├── parser/       OSM XML / PBF 解析器
│   ├── format/       .osmx 二进制读写 + JSON 导出
│   └── provider/     DataProvider / DataProviderCatalog / FeatureIterator /
│                     DataProviderRegistry / DataSourceURI +
│                     内存 / SQLite / PostgreSQL 实现（已实现）
├── algo/       算法层：对数据做计算
│   ├── stats/        统计
│   └── qa/           质检/拓扑（后续 cleaner 也在此层）
└── layer/      图层层：VectorLayer / EditBuffer（规划中）
```

依赖规则（单向，无环）：

```
data.geometry ──→ （仅 GEOS/PROJ/QtCore）
data.feature  ──→ data.geometry
io            ──→ data
algo          ──→ data
layer         ──→ io + data + algo
```

- `Feature` 不持有 `Fields`（由 VectorLayer 持有，Feature 只按索引存值）。
- `Geometry.h` 不包含 `geos_c.h`（只前置声明 `GEOSGeom_t`），使用方无需 GEOS 头文件。
- `Geometry` 对 `CoordinateTransform` 只前置声明；`transformed()` 需要任意 CRS 转换，仍待 PROJ 后端落地（v1 只覆盖固定基准面与 EPSG:3857）。
- include 一律以 `src/core` 为根（如 `#include "data/feature/Fields.h"`）。

## 4. 技术决策记录

| # | 决策点 | 结论 | 理由（详见设计会话） |
|---|--------|------|----------------------|
| 1 | Geometry 存储 | GEOS 为唯一真源，**不加 WKB 缓存** | 避免双状态失效 bug 与双份内存；WKB 只在 Provider 边界按需生成 |
| 2 | 属性存储 | `QVector<QVariant>` 按索引 + Fields 对齐；名称访问走 `fields().indexOf()` | QGIS 同款；QHash 每要素哈希开销 ×百万要素不可接受，且丢顺序 |
| 3 | getFeatures 返回 | 值类型句柄 `FeatureIterator`（move-only，析构自动 close） | 裸指针违反 RAII 原则；QGIS 的 QgsFeatureIterator 同款 |
| 4 | EditBuffer 归属 | VectorLayer 持有，EditBuffer 本身纯数据 | 生命周期随编辑会话；"读时合并缓冲"需单点实现 |
| 5 | CoordinateTransform 多线程 | v1 为纯静态函数、无全局状态，天然线程安全；远期接 PROJ 时实例不跨线程共享，内部 thread_local 上下文 + PJ 缓存 | v1 只做 GCJ02/BD09 与 EPSG:3857，不需要 PROJ；PROJ 的 PJ 单线程约束留给后续的任意 WKT 转换 |
| 6 | SpatialIndex | 自研薄封装 GEOS STRtree，不依赖 QGIS 库 | QGIS core 依赖过重且自相矛盾；STRtree 久经考验 |

## 5. 关键约定

### 5.1 FeatureId 取值规则

- `>= 0`：Provider 分配的正式 id（PostGIS 序列可能从 0 或 1 起，勿假设）。
- `-1`（`kNullId`）：无效/缺失标识。
- `< -1`：编辑缓冲为未提交新要素分配的临时 id（从 -2 起递减），commit 后由 Provider 重分配。
- **偏离 QGIS**：QGIS 的 `FID_IS_NEW(fid)` 为 `fid < 0`，`-1` 也被判为"新要素"；本项目 `isNew()` 为 `< kNullId`，显式修正这一历史语义瑕疵。

### 5.2 NULL 约定（全链路一致，导入 bug 头号来源）

- 无效 `QVariant` 与**空字符串**统一映射为 NULL（`Fields::convertValue`、`Feature::attribute` 越界/缺失同理）。
- 与空字符串 `""`、数值 0 严格区分。
- Provider 导入链路必须遵守同一条约定，否则 PostGIS 的 `''` 与 `NULL` 互相污染。

### 5.3 几何 null 与 empty

- `Geometry::isNull()`：不持有几何（SQL NULL）。
- `Geometry::isEmpty()`：null 或持有但为空（`POINT EMPTY`），null 视为 empty（与 QGIS 一致）。

### 5.4 线程安全

| 类别 | 约定 |
|------|------|
| FeatureId / CRS | 不可变值类型，任意跨线程 |
| Fields / Feature（仅 id+属性操作） | 只读共享安全，修改需外部同步 |
| **Geometry / 含几何的 Feature** | **实例构造/使用/析构必须同线程**（GEOS 连并发读同一实例都不安全）；跨线程请 `asWkb()` 序列化后重建，worker→GUI 边界由 VectorLayer 负责 |
| DataProvider / VectorLayer（后续） | QObject，信号跨线程由 Qt 队列接管 |

### 5.5 错误处理

- 常规错误通道：返回值 + `lastError()`（Provider/VectorLayer 落地时实现）。
- `Geometry` 静态工厂：失败返回 null 几何 + `QString *error` 出参；度量失败返回 NaN；谓词失败返回 false。不抛异常。

## 6. 可选依赖机制（GEOS / PROJ）

- 机器相关配置一律走环境变量，仓库不保存绝对路径：`OSM_QT_ROOT`（Qt）、
  `OSM_GEOS_ROOT`（GEOS 安装/构建目录，含 geos-config.cmake）、后续 `OSM_PROJ_ROOT`。
- **GEOS 缺失时的桩策略**：`geometry/GeometryStub.cpp` 提供全部符号的桩实现
  （几何恒为 null、度量 NaN、工厂报错），保证 `Feature` 等按值持有 `Geometry`
  的类始终可链接。装好 GEOS 后重新配置，构建自动切换到 `Geometry.cpp` 真实实现。
- **Release-only 的 GEOS 构建**：Debug 等配置的导入库/DLL 路径若不存在，
  自动回退指向 Release 产物（GEOS C API 的分配/释放都在库内部完成，跨 CRT
  边界安全）。完整 Debug 版 GEOS 不受影响。
- **版本判断只许用 MAJOR/MINOR**：dev 版构建的 `GEOS_VERSION_PATCH` 是
  `"0dev"` 这类非整数 token，参与算术会编译失败。
- GEOS C API 约定（3.16 实测）：WKT/GeoJSON 的 reader/writer 均以
  **上下文句柄为第一参数**；每线程一个 `thread_local` 上下文（`GEOS_init_r`
  /`GEOS_finish_r` RAII）；GeoJSON writer 的 C API 无精度设置函数。
- 测试进程的 PATH 由 `tests/CMakeLists.txt` 注入 Qt bin 与 GEOS DLL 目录；
  `scripts/env.bat` / `scripts/run.bat` / `.vscode/launch.json` 同步带上 GEOS DLL。

## 7. 已实现类与偏离记录

| 类 | 状态 | 关键决策 / 偏离 |
|----|------|-----------------|
| `FeatureId` | ✅ 含测试 | 强类型包装（QGIS 用裸 typedef）；`isNew()` 排除 kNullId（见 5.1） |
| `FieldType` / `Field` / `Fields` | ✅ 含测试 | PostgreSQL 类型映射不放 core（原则 2），通用名互转 + Provider 侧窄映射 |
| `WkbType` | ✅ 含测试 | OGC 类型码；GEOS 内部 LINEARRING 归类为 LineString |
| `Geometry` | ✅ 含测试（需 GEOS） | null/empty 两态；`operator==` 拓扑相等（null==null 为 true）；`asGeoJson` 无精度参数（C API 未暴露） |
| `Feature` | ✅ 含测试 | 不持有 Fields；`setAttribute` 越界自动扩充（与 QGIS 一致）；`takeGeometry()` move 语义 |
| `CoordinateReferenceSystem` | ✅ 含测试 | **偏离规格**：暂不用 PROJ 封装，纯 authId 存储/解析（见下） |
| `CoordinateTransform` / `CrsCatalog` | ✅ 含测试（v1） | **偏离规格**：不依赖 PROJ；覆盖 WGS84/CGCS2000/GCJ02/BD09，以及 EPSG:3857、3395、UTM、CGCS2000 3° GK；无 WKT/任意 EPSG |
| `SpatialIndex` | 🔲 待实现 | 按设计顺序推进 |

**CoordinateReferenceSystem 与规格的偏离**：规格写"内部用 PROJ 封装"。v1 只做
authId 级表示（解析/规范化/比较/epsgCode），不触 PROJ——QGIS 的
QgsCoordinateReferenceSystem 在 authId 级操作同样不建 PROJ 对象。

**CoordinateTransform 与规格的偏离**：规格写"PROJ 上下文 + 任意 CRS 转换"。
v1 实现作业需要的两组能力——WGS84/CGCS2000/GCJ02/BD09 基准面互转，以及 Web/World Mercator、WGS84 UTM、CGCS2000 3° 高斯-克吕格的正反算，
公式内置、零外部依赖，便于跨平台构建与单元测试。WKT 导入导出、`isGeographic`、
任意 EPSG 之间的转换仍未实现，`Geometry::transformed()` 也继续留待后续；
精度证据见 [坐标转换验证报告](../reports/coord-transform-validation.md)。

Provider 层（`DataProvider` / `DataProviderRegistry` / `DataSourceURI` / 内存 /
SQLite / PostgreSQL）与只读目录发现接口 `DataProviderCatalog` 已落地；Catalog
只枚举空间表与元数据，不统计要素数，GUI 不执行数据库方言 SQL。

## 8. 测试策略

- QtTest，`tests/tst_*.cpp` 命名；纯数据类零外部依赖（内存构造）。
- 依赖 GEOS 的用例用 `OSM_WB_HAVE_GEOS` 宏守卫（由 `osm_core` 的 PUBLIC
  compile definition 传递），装 GEOS 后自动启用；`tst_geometry` 整体按
  `OSM_WB_WITH_GEOS` 开关。
- 当前：启用 SQLite/GEOS 时 27 个测试目标，全部通过；未启用 SQLite 时为 24 个
  （少 `tst_sqlitecatalog` / `tst_browserworker` / `tst_sqliteprovider` 三个目标）；
  若 GEOS 也未启用，再少 `tst_geometry`。

## 9. 进度与待确认项

- 进度：FeatureId → Fields → Geometry → Feature → CoordinateReferenceSystem →
  CoordinateTransform（v1，PROJ-free）已落地；下一批
  DataProvider/DataSourceURI（已落地）→ EditBuffer → VectorLayer → SpatialIndex，
  以及 CoordinateTransform 的 PROJ 后端（任意 CRS / WKT）。
- Browser（磁盘目录 / PostgreSQL / SQLite 浏览、连接管理）已接入 app。
- 待用户拍板：① 新模块命名空间 `core`（现有 OSM 代码为 `osm::`）；②
  `src/core` 是否要独立成库；③ PROJ 安装方式（conda/vcpkg/OSGeo4W/自编译）。
