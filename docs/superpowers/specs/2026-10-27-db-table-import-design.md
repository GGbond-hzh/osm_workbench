# 数据库表格识别与导入图层的设计规格（仿 QGIS Browser）

> 状态：设计已确认，实现中（2026-10-27）
> 分支：`feature/db-table-import`
> 关联文档：[GUI Browser 面板设计](2026-10-22-gui-browser-design.md)、
> [数据提供抽象](2026-10-19-data-provider-design.md)、
> [Browser 文件拖放设计](2026-10-26-browser-file-drag-design.md)

## 1. 目标与范围

把 Browser 从「只能看空间表」升级成 QGIS 那样的数据库入口：

1. **识别数据库中的数据**：SQLite（SpatiaLite）与 PostgreSQL（PostGIS）里
   *所有* 用户表都出现在树里；空间表按几何类型显示点/线/面图标，普通属性表
   显示表格图标。
2. **右键表格 → 浮窗菜单**：`导入到图层`、`新建表格…`、`执行 SQL…`、`刷新`。
3. **拖拽表格到图层面板或地图画布**，直接生成图层并显示。
4. **不支持的数据弹窗警告**：普通属性表、缺少整数主键、坐标系无法换算、
   几何类型未知、数据库连接失败等，一律弹出说明原因的警告框。

不在本轮范围：图层持久化到工程文件、样式（符号化）编辑、数据库图层的在线
编辑与写回（导入后是只读显示快照）、属性表视图、多表批量导入、视图/物化视图、
非 4326/4490/3857 的坐标系重投影。

## 2. 已确认的决策

| # | 决策点 | 结论 |
|---|--------|------|
| 1 | 数据库图层是否进入 `FileLayer` 列表 | **不进入**。OSM 文件图层承载解析/编辑/导出/拓扑语义，数据库图层只承载「显示几何」，两者分列表 |
| 2 | 目录枚举范围 | 用户库里的所有 `BASE TABLE`（SQLite `sqlite_master` 的 table），不含视图与内部元数据表 |
| 3 | 空间表标记 | `DataProviderLayerInfo` 增加 `spatial` 字段；`geometryColumn` 为空且 `spatial=false` 即普通属性表 |
| 4 | 导入后的数据形态 | 一次性读取为不可变 `MapScene`（与 OSM 同款经纬度框架），不保持 Provider 打开 |
| 5 | 支持的坐标系 | EPSG:4326 / 4490（经纬度直通）、EPSG:3857 / 900913（Web 墨卡托反算）；其余弹窗警告 |
| 6 | 要素数上限 | 单表最多导入 50 万要素，超出截断并在事件日志与状态栏提示 |
| 7 | SQL 控制台执行线程 | GUI 线程同步执行 + 等待光标，结果最多显示 1000 行；PostgreSQL 连接超时 5 s |
| 8 | 新建表格 | 属性列（名称 + 类型）+ 可选几何列（类型 + SRID），SQLite 走 SpatiaLite `AddGeometryColumn`，PostgreSQL 走 `geometry(Type,srid)` |

## 3. 现状与约束

- `DataProviderCatalog::listLayers()` 目前只返回 `JOIN geometry_columns` 的结果，
  普通属性表在 Browser 里完全不可见（`plain` 表连节点都没有）。
- `DataSourceURI` / `DataProvider` / `FeatureIterator` / `Geometry`（GEOS）已具备，
  读取要素与元数据不需要新依赖；`Geometry` 只暴露 WKB/WKT，取坐标要自己解析
  WKB（Layer 侧 20 行代码，比引 WKT 文本解析更稳）。
- 渲染层以 `MapScene`（lon/lat + `QPainterPath`）为唯一输入，`prepareMapScene()`
  负责网格索引；因此数据库图层只要构造出 `MapScene`，渲染、缩放、拾取、
  「缩放到图层」全部免费获得。
- 地图点要素绘制有 `points.size() < 2000 || zoom >= 8` 的密度保护；数据库点图层
  需要绕过它（`MapScene::densePoints` 标记，默认 false，不影响 OSM）。
- 现有测试 `tst_sqlitecatalog` / `tst_browserworker` 断言「只返回 3 个空间表」，
  本轮要改成「4 个表（含 plain），其中 3 个 spatial」。

## 4. 架构与数据流

```
BrowserDock（表格节点）
  ├─ 右键「导入到图层」──────────┐
  └─ 拖拽（kBrowserTableMimeType）│
        ├─► LayersDock.dropEvent ─┤
        └─► MapCanvasWidget.drop ─┴─► MainWindow::confirmDatabaseTableDrop()
                                          │ 不支持 → QMessageBox::warning
                                          │ 支持   → 确认框
                                          ▼
                                   BrowserDock::importTable(ref)
                                          │ 异步（BrowserWorker 线程）
                                          ▼
                              app::buildVectorLayer(request)   ← 纯函数，可单测
                                 ├─ Provider → FeatureIterator
                                 ├─ WKB → QPainterPath（+ CRS 换算 → lon/lat）
                                 └─ MapScene + prepareMapScene
                                          │ vectorLayerReady(result)
                                          ▼
                              AppController::addVectorLayer() → layersChanged
                                          ▼
                              画布重绘 / 图层面板新增一行 / 自动缩放到范围
```

职责边界：

- `core`：目录枚举（`spatial` 标记）、`SqlSession`（执行 SQL）、`createTable`。
  不出现任何界面文字以外的 app 概念。
- `app::buildVectorLayer()`：唯一把「数据库表」变成「可渲染几何」的地方，
  不碰界面，失败原因写成中文 `error`。
- `BrowserDock`：枚举、节点、右键菜单、拖拽载荷、`importTable()` 入口与统一校验。
- `AppController`：数据库图层列表（可见性 / 顺序 / 边界），不改 OSM 文件语义。
- `MainWindow`：拖放确认、警告框、事件日志。
- `LayersDock` / `MapCanvasWidget`：只识别 MIME 并转发，不加载。

## 5. 详细设计

### 5.1 目录枚举（core）

`DataProviderLayerInfo` 增加 `bool spatial = true;`。

- SQLite：`sqlite_master` 中 `type='table'`、名字不以 `sqlite_` 开头、且不在
  内部元数据表黑名单（`spatial_ref_sys`、`geometry_columns`、
  `views_geometry_columns`、`virts_geometry_columns`、`topology_layers`、
  `topologies`、`sql_statements_log`）里的表全部返回；`geometry_columns` 存在
  则关联出几何列信息，否则 `spatial=false`。
- PostgreSQL：`information_schema.tables`（`BASE TABLE`，排除 `pg_catalog` /
  `information_schema` / `pg_*`）左连接 `geometry_columns`。`geometry_columns`
  查询失败（未装 PostGIS）时降级为「只列属性表」，不整表失败。

### 5.2 SQL 会话（core）

```cpp
namespace core {

struct SqlResultSet {
    QStringList columns;
    QVector<QVector<QVariant>> rows;
    bool truncated = false;      // 超过 kMaxSqlRows 行
    qint64 affectedRows = -1;    // 非查询语句
};

class SqlSession {
public:
    static std::unique_ptr<SqlSession> open(const DataSourceURI &uri, QString *error);
    virtual QString providerKey() const = 0;
    virtual bool isValid() const = 0;
    virtual bool execute(const QString &sql, SqlResultSet *result, QString *error) = 0;
    virtual void close() = 0;
};

QStringList splitSqlStatements(const QString &script);   // 尊重 '…' / "…" / $$…$$
bool executeScript(SqlSession &session, const QString &script,
                   QVector<SqlResultSet> *results, QString *error);
}
```

- SQLite：原生 sqlite3，打开读写、尽力加载 `mod_spatialite`（失败不致命，
  只是没有 `ST_*` 函数），`PRAGMA trusted_schema=ON`。
- PostgreSQL：Qt6::Sql QPSQL，每次 `open()` 使用唯一连接名，`connect_timeout=5`，
  析构时移除连接。
- 行数上限 1000（`SqlResultSet::truncated` 为真时界面提示「结果已截断」）。

### 5.3 建表（core）

```cpp
enum class SqlFieldType { Text, Integer, Real, Boolean, Date };

struct TableFieldDefinition { QString name; SqlFieldType type = SqlFieldType::Text; };

struct TableDefinition {
    QString schema;                                  // PostgreSQL；SQLite 忽略
    QString name;
    bool spatial = true;
    WkbType geometryType = WkbType::Point;
    int srid = 4326;
    QString geometryColumn = QStringLiteral("geom");
    QVector<TableFieldDefinition> fields;            // 不含几何列与主键
};

bool createTable(const DataSourceURI &uri, const TableDefinition &definition,
                 QString *error);
```

标识符必须以字母/下划线/中文开头，不得包含引号或分号；生成的主键列固定名
`id`（SQLite: `INTEGER PRIMARY KEY AUTOINCREMENT`；PostgreSQL: `serial PRIMARY KEY`）。

### 5.4 几何转换（app）

```cpp
namespace app {

bool isSupportedCrs(const core::CoordinateReferenceSystem &crs);
QString crsUnsupportedReason(const core::CoordinateReferenceSystem &crs);
bool isSupportedGeometryType(core::WkbType type);

struct VectorLayerRequest {        // 与 app::TableMetadataRequest 同构，避免双份字段
    TableMetadataRequest table;
    bool spatial = true;
    QString issue;
};

struct VectorLayerResult {
    QString layerId;
    QString displayName;
    QString sourceText;      // 不含密码
    QString crsAuthId;
    QString geometryTypeName;
    qint64 featureCount = 0;
    qint64 importedCount = 0;
    QString error;           // 非空 = 失败（可直接弹框）
    QString warning;         // 非空 = 成功但有提示（截断等）
    std::shared_ptr<const MapScene> scene;
};

QString unsupportedTableReason(const VectorLayerRequest &request);  // 空 = 可导入
VectorLayerResult buildVectorLayer(const VectorLayerRequest &request);
}
```

WKB 解析支持 ISO/OGC 的 Point/MultiPoint/LineString/MultiLineString/Polygon/
MultiPolygon/GeometryCollection，忽略 Z/M 附加坐标与 EWKB 的 SRID 头；多边形
用 `Qt::OddEvenFill`（与 OSM multipolygon 一致）。

样式沿用现有 `MapFeature::Style::Generic`（灰线 + 浅灰面）与点要素圆点，
不新增样式枚举，避免触碰渲染器的 8 元素配色数组。

### 5.5 Browser 界面

- 图标：`browser-point` / `browser-line` / `browser-polygon` / `browser-table`。
- 节点文本：空间表 `name` 或多几何列时 `name [geomcol]`；普通属性表 `name`。
- tooltip：schema、几何列、几何类型、CRS、key、issue。
- 右键菜单（Table）：`导入到图层`、`新建表格…`、`执行 SQL…`、`刷新`；
  数据库/连接/schema 节点额外提供后两项。
- 拖拽：`BrowserTree::mimeData()` 对 `NodeKind::Table` 返回
  `application/x-osm-workbench-browser-table`（JSON：连接参数 + 表定位 +
  空间标记 + 类型/CRS/issue）。载荷含密码，仅在进程内的拖放事务中传递，
  不落盘、不写日志。
- `BrowserDock::importTable(ref)`：先 `unsupportedTableReason()`，不支持直接
  `QMessageBox::warning`；支持则异步加载并 `vectorLayerReady()`。

### 5.6 图层面板与画布

- `LayersDock` 顶部显示数据库图层（无子项，两列：名称 / `N 个要素`），
  勾选切换可见性，双击定位，右键 `缩放到图层` / `上移` / `下移` / `移除图层`。
- 两个控件都接受表格 MIME，转成 `databaseTableDropped(const app::DatabaseTable &)`，
  由 `MainWindow::confirmDatabaseTableDrop()` 统一确认。
- `MapScene` 增加 `bool densePoints = false`；渲染器在 `densePoints` 时不做
  「少于 2000 点 / zoom>=8」的点密度保护。

### 5.7 新建表格与 SQL 控制台（app/ui/dialogs）

- `NewTableDialog`：数据源信息、表名、可选几何（类型 + SRID + 列名）、
  属性列（名称 + 类型，可增删）；确定后调用 `core::createTable()`，失败留在
  对话框内显示原因。
- `SqlConsoleDialog`：等宽编辑框 + `执行` / `清空` / `关闭`，下方结果表格与
  状态行；查询显示前 1000 行，非查询显示影响行数；DDL/DML 成功后发
  `schemaChanged()`，Browser 刷新当前节点。

## 6. 错误与边界

| 场景 | 行为 |
|------|------|
| 普通属性表（无几何列） | 警告框「该表不含几何列，无法导入地图图层」；不加载 |
| `issue` 非空（如缺整数主键） | 警告框显示 issue 原文；不加载 |
| 坐标系不在支持列表 | 警告框列出该表 CRS 与支持的列表 |
| 几何类型 Unknown | 警告框「无法识别几何类型」 |
| 数据库连接/读取失败 | 警告框 + 事件日志，错误来自 Provider（不含密码） |
| 要素数超过 50 万 | 成功导入前 50 万，`warning` 提示「已截断」 |
| 同一张表重复导入 | 按 `layerId` 覆盖，不产生第二行 |
| 拖入非表格节点 | 拖拽不启动（`mimeData()` 返回 nullptr） |
| SQL 语句为空 | 状态行提示「请输入 SQL」 |
| SQL 执行失败 | 结果区显示错误原文，不弹模态框（便于连续改语句） |
| 建表名重复/非法 | 对话框内联错误，不关闭 |

## 7. 测试

| 测试 | 覆盖 |
|------|------|
| `tst_sqlitecatalog`（改） | 4 个表全部返回、`plain.spatial == false`；无 SpatiaLite 的库仍能列出属性表 |
| `tst_browserworker`（改） | `listSqlite` 返回 4 项；新增 `loadVectorTable` 用例（roads 表导入出线要素） |
| `tst_sqlsession`（新） | `splitSqlStatements` 的引号/注释/多语句；SQLite 上 DDL+DML+SELECT；行数截断；`createTable` 建空间表后能被目录识别 |
| `tst_vectorlayers`（新） | 支持/不支持的 CRS 与几何类型判定；WKB→MapScene 的点/线/面数量、范围、多边形填充标记；非空间表与缺主键的拒绝原因 |
| `tst_browser`（改） | 表格拖拽载荷往返；表格节点右键菜单包含三项（通过 `QAction` 文本断言）|

离屏 UI 测试统一 `-platform offscreen`，SQLite 用例在 `mod_spatialite` 不可用时
`QSKIP`，PostgreSQL 用例沿用 `OSM_TEST_PG_URI` 开关。

## 8. 已知限制

- 无重投影：只支持 4326/4490/3857/900913，其他坐标系明确拒绝。
- 导入是快照：数据库后续变更不会自动刷新（可重新导入同一张表覆盖）。
- SQL 控制台在 GUI 线程同步执行，极慢查询会卡住界面（连接超时 5 s，
  行数上限 1000）。
- 不支持视图、物化视图与复合主键表。
- 数据库图层不参与导出、拓扑检查与编辑会话（这是 OSM 文件图层的语义）。
