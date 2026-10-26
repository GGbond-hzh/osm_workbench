# GUI Browser 面板设计与实施规格

> 状态：设计已确认，待实现（2026-10-22）
> 日期：2026-10-22
> 关联文档：[core 通用 GIS 库设计](../../design/core-library-design.md)、
> [数据提供抽象](2026-10-19-data-provider-design.md)

## 1. 目标与范围

在 GUI 左侧新增一个 QGIS 风格的 **Browser** 停靠面板，用统一入口浏览文件系统与两类数据库数据源：

- 本机盘符与目录（C:、D: …），双击其中的 SQLite 文件加入 Browser。
- PostgreSQL / PostGIS：管理保存的连接配置，浏览 schema、空间表与字段元数据。
- SQLite / SpatiaLite：管理最近打开的数据库文件，浏览空间表与字段元数据。

第一版定位是**数据源发现与结构浏览**，不把表加载到地图，也不提供属性表预览。数据库方言、连接与元数据查询全部留在 `core` 的 Provider 层，GUI 只消费统一的 Catalog 接口。

Browser 只负责发现与浏览；数据库本身保持可写。数据的编辑、检测与校正由 Provider 的写 API 与后续编辑工具承担，本面板不限制这些能力。

### 1.1 本轮交付

- `core::DataProviderCatalog` 接口与 `DataProviderLayerInfo` 元数据类型。
- PostgreSQL / SQLite 两个 Catalog 实现，经 `DataProviderRegistry` 注册与创建。
- `Browser` 停靠面板：盘符/目录懒加载、PostgreSQL/SQLite 根节点、右键菜单、连接/密码流程。
- PostgreSQL 新建/编辑连接对话框与配置持久化（不保存密码）。
- 主窗口默认布局、面板菜单、重置布局、主题图标。
- 单元测试、SQLite 临时库集成测试、受环境变量控制的 PostgreSQL 集成测试、UI 冒烟测试。

### 1.2 明确不在范围

- 表加载到地图、属性表预览、拖放、搜索/过滤。
- 非空间表浏览（只列 Provider 能打开的空间表）。
- XML 连接导入/导出，以及任何形式的密码落盘。
- SSH 隧道、SSL 参数、连接池、测试连接按钮。
- 空间表的要素数量统计（避免对大表执行 `COUNT(*)`）。
- 多个几何列合并成一个节点：每个（表，几何列）组合单独列一项，保证与 Provider 的单几何列模型一致。

> 2026-10-26 扩展：文件枚举与拖放加载已由
> [Browser 文件浏览与拖放加载设计规格](2026-10-26-browser-file-drag-design.md)
> 定义；表加载到地图仍不在范围。

## 2. 已确认的决策

| # | 决策点 | 用户选择 / 结论 |
|---|--------|-----------------|
| 1 | 第一版接入范围 | 浏览结构与元数据，不加载地图 |
| 2 | 面板形态 | 可移动 `QDockWidget`；默认左侧上下分栏，Browser 在上、图层在下 |
| 3 | 密码持久化 | 不保存密码；每次运行首次连接时提示，成功后仅缓存于内存 |
| 4 | 连接管理 | 新建连接即保存一份本地配置；不提供 Load/Save Connections 与 XML 导入导出 |
| 5 | 已保存配置 | 保留名称/主机/端口/数据库/用户名，移除密码 |
| 6 | SQLite 入口 | 同时支持盘符中双击 `.sqlite/.sqlite3/.db` 与 SQLite 根右键「添加数据库…」 |
| 7 | 数据源元数据来源 | Provider 层新增 Catalog API，GUI 不直接写 PostGIS/SpatiaLite 查询 |
| 8 | 线程模型 | 数据库操作在 Browser 专用 worker 线程执行，GUI 线程只做文件系统与树更新 |

## 3. 现有基础与约束

- `DataSourceURI` 负责 URL 风格描述；`toString()` 含密码，日志必须使用 `toMaskedString()`。
- `PostgresDataProvider` 使用 Qt6::Sql/QPSQL，连接选项 `connect_timeout=5`，错误文本不含密码。
- `SqliteDataProvider` 使用原生 sqlite3 + 运行期 `mod_spatialite`；扩展搜索顺序为 URI `spatialite=` → `OSM_SPATIALITE_ROOT` → PATH。
- SQLite 3.51 下必须先 `PRAGMA trusted_schema=ON` 再加载/使用 SpatiaLite，否则元数据操作会报 `unsafe use of GeometryConstraints()`。
- SpatiaLite `geometry_columns.geometry_type` 可能是整数（2 = LINESTRING），也可能是类型名；映射必须两者兼容。
- Provider 的 key 规则：PostgreSQL 为单列整数主键或单列整数唯一索引；SQLite 优先 `fid`，否则单列整数主键/唯一索引。
- `DataProvider` 与底层连接绑定创建线程；本设计确保 Catalog / Provider 只在 worker 线程创建、使用、销毁。
- 现有 GUI 面板统一采用 `QDockWidget + QTreeWidget + 自定义右键菜单`，Browser 沿用该模式。
- 新增停靠面板后需要提升布局状态版本，避免旧的 `saveState` 让 Browser 不可见。

## 4. 架构总览

```
┌──────────────────────────── GUI 线程 ────────────────────────────┐
│ MainWindow                                                       │
│  └ BrowserDock (QDockWidget)                                     │
│      ├ 盘符/目录：QDir 懒加载（GUI 线程）                         │
│      ├ 树节点、右键菜单、密码提示、连接对话框                     │
│      └ 请求/结果信号（requestId）                                 │
└───────────────┬─────────────────────────────────────────────────┘
                │ queued connections
┌───────────────▼──────────── BrowserWorker（专用 QThread）────────┐
│  ├ 创建 DataProviderCatalog → listLayers()                       │
│  └ 创建 DataProvider → 复制 fields()/crs()/wkbType() → 销毁       │
└───────────────┬─────────────────────────────────────────────────┘
                │ core::DataProviderRegistry
┌───────────────▼─────────────────────────────────────────────────┐
│ core/io/provider                                                 │
│  ├ DataProviderCatalog（新接口）                                 │
│  ├ PostgresCatalog（PostGIS 查询）                               │
│  └ SqliteCatalog（SpatiaLite 查询）                              │
└─────────────────────────────────────────────────────────────────┘
```

职责边界：

- `core` 只描述“有哪些空间层、每层的主键/几何列/CRS/类型”，不感知 Browser、QSettings、密码提示。
- `BrowserWorker` 负责把连接配置变成 URI、调用 core、把结果转成可跨线程的值类型。
- `BrowserDock` 负责展示、交互、密码缓存与持久化入口；不直接访问数据库。

## 5. Core Catalog API

### 5.1 新文件与类型

新增 `src/core/io/provider/DataProviderCatalog.h`（纯接口头文件）：

```cpp
namespace core {

struct DataProviderLayerInfo
{
    QString schema;              // PostgreSQL schema；SQLite 为空
    QString name;                // 表名
    QString geometryColumn;      // 空间列名
    QString keyColumn;           // 整数主键/单列唯一键；空表示不满足 Provider 要求
    WkbType wkbType = WkbType::Unknown;
    CoordinateReferenceSystem crs;
    QString issue;               // 非空：该表不能由 Provider 打开的原因
};

class DataProviderCatalog
{
public:
    virtual ~DataProviderCatalog() = default;

    /** 列出所有可浏览的空间层。失败返回 false，原因写入 error。 */
    virtual bool listLayers(QVector<DataProviderLayerInfo> *layers,
                            QString *error) = 0;
};

} // namespace core

Q_DECLARE_METATYPE(core::DataProviderLayerInfo)
Q_DECLARE_METATYPE(QVector<core::DataProviderLayerInfo>)
```

约定：

- 不使用异常；失败返回 `false` + 中文 `error`。
- 一个 `DataProviderLayerInfo` 对应一个（表，几何列）组合；同表多几何列会产生多项。
- `schema` 在 SQLite 下为空；表名/几何列保持数据库原始大小写。
- `crs` 由 `srid > 0` 映射为 `EPSG:<srid>`；`srid <= 0` 时为无效 CRS。
- 不统计要素数量。

### 5.2 Provider 静态工厂

`PostgresDataProvider` 与 `SqliteDataProvider` 各增加：

```cpp
static std::unique_ptr<DataProviderCatalog> createCatalog(const DataSourceURI &uri,
                                                          QString *error);
```

- URI 只包含连接信息，不要求 `layer`：
  - PostgreSQL：`postgresql://user:pass@host:5432/dbname`
  - SQLite：`sqlite:///D:/data/city.sqlite`
- 创建阶段只保存/校验连接参数，不立即连接；`listLayers()` 时才建立连接。
- 失败返回 `nullptr`，原因写入 `error`；错误文本不得包含密码。
- 两个 Provider 头文件前置声明 `DataProviderCatalog`，不暴露具体 Catalog 类。

### 5.3 Registry 扩展

`DataProviderRegistry` 增加与 Provider 对称的 Catalog 工厂：

```cpp
using CatalogFactory = std::function<std::unique_ptr<DataProviderCatalog>(
    const DataSourceURI &, QString *error)>;

bool registerCatalogProvider(const QString &key, CatalogFactory factory);
QStringList catalogProviderKeys() const;

std::unique_ptr<DataProviderCatalog> createCatalog(const DataSourceURI &uri,
                                                   QString *error = nullptr) const;
std::unique_ptr<DataProviderCatalog> createCatalog(const QString &uri,
                                                   QString *error = nullptr) const;
```

语义：

- key 大小写不敏感，重复注册覆盖旧工厂，空 key/空工厂拒绝。
- 未注册或工厂失败返回 `nullptr`；工厂未写原因时由 Registry 填通用说明。
- `registerBuiltinProviders()` 同时注册 Catalog：
  - `postgresql`、`postgres` → `PostgresDataProvider::createCatalog`
  - `sqlite` → `SqliteDataProvider::createCatalog`（仅 `OSM_WB_HAVE_SQLITE`）
  - `memory` 没有 Catalog，不注册。
- 线程安全约束与 Provider 注册相同：注册在启动阶段完成，之后只读并发安全；工厂只在调用线程创建对象。

### 5.4 PostgreSQL Catalog 实现

实现为 `PostgresDataProvider.cpp` 内的文件局部类 `PostgresCatalog`，与 Provider 共享文件局部的连接打开辅助函数。

- 抽取 `openPostgresDatabase(baseUri, connectionName, QSqlDatabase *out, QString *error)`：
  - 从 Provider 现有的 `openConnection()` 提取，保持 `connect_timeout=5`、QPSQL 缺失提示、错误文本格式不变。
  - Provider 与 Catalog 都调用该辅助函数；Provider 现有行为与测试不得改变。
- 连接名使用 `osm_wb_pg_catalog_<counter>`，析构时先销毁 `QSqlDatabase` 句柄，再 `QSqlDatabase::removeDatabase()`。
- `listLayers()`：
  1. 查询 PostGIS `geometry_columns` 的 `f_table_schema / f_table_name / f_geometry_column / srid / type`。
  2. 排除 `pg_catalog`、`information_schema` 与 `pg_%` 系统 schema；其余 schema（含 `public` 与用户 schema）按 schema、表、几何列排序。
  3. 批量查询主键/单列唯一索引信息，避免逐表 N+1：优先单列整数主键；没有主键时接受单列整数唯一索引；都没有则 `keyColumn` 为空、`issue = "缺少整数主键或单列整数唯一索引"`。
  4. `type` 用 `wkbTypeFromName()` 映射；`srid` 用 `CoordinateReferenceSystem::fromEpsgCode()` 映射。
  5. 每个（表，几何列）生成一项；`issue` 为空表示 Provider 可用。
- 只执行 SELECT；不创建/修改任何数据库对象。

### 5.5 SQLite Catalog 实现

实现为 `SqliteDataProvider.cpp` 内的文件局部类 `SqliteCatalog`。

- 与 Provider 共享文件局部的 SQLite 打开与 SpatiaLite 加载辅助函数；加载前设置 `PRAGMA trusted_schema=ON`。
- 优先以 `SQLITE_OPEN_READONLY` 打开，降低浏览期间误写风险。
  - 若只读打开失败（例如热日志恢复需要写权限），或只读连接下 SpatiaLite 初始化失败，回退到 `SQLITE_OPEN_READWRITE`；回退后仍只执行 SELECT/PRAGMA。回退原因写在代码注释中，不向用户暴露为错误。
  - 文件不存在/无权限/不是 SpatiaLite 库时返回明确中文错误。
- `listLayers()`：
  1. 查询 `geometry_columns` 的 `f_table_name / f_geometry_column / geometry_type / srid`。
  2. `geometry_type` 同时兼容整数码与类型名：整数走 `wkbTypeFromOgcCode()`，文本走 `wkbTypeFromName()`。
  3. 每个（表，几何列）一项，按表名、几何列排序。
  4. 逐表用 `PRAGMA table_info` + `PRAGMA index_list/index_info` 识别 key：优先列名 `fid`；否则第一个单列整数主键；再否则单列整数唯一索引。找不到时 `keyColumn` 为空、`issue = "缺少整数主键或单列整数唯一索引"`。
  5. `srid` 映射规则同 PostgreSQL。
- 目录查询不调用任何写语句；不创建空间元数据表。数据库的写能力由 Provider 的编辑 API 承担。

### 5.6 URI 构造与安全

- 连接 URI 一律用 `QUrl` 构造并设置 `userName/password/host/port/path`，用 `FullyEncoded` 输出；禁止手工拼接字符串。
- SQLite 用 `QUrl::fromLocalFile(path)` 后把 scheme 改为 `sqlite`。
- 表级 Provider URI 在连接 URI 上追加查询参数：`schema`（仅 PostgreSQL）、`layer`、`geometry`、`key`（已知时）。
- 任何日志/事件只允许使用 `DataSourceURI::toMaskedString()`；密码不出现在 `qDebug`、异常文本、工具提示与 QSettings 中。

## 6. Browser 面板设计

### 6.1 布局与主窗口接入

- 新增 `BrowserDock : QDockWidget`，`objectName = "BrowserDock"`，`allowedAreas = Qt::AllDockWidgetAreas`，`setMinimumWidth(200)`。
- 默认布局：左侧 Browser 在上、LayersDock 在下：

```cpp
addDockWidget(Qt::LeftDockWidgetArea, m_browserDock);
addDockWidget(Qt::LeftDockWidgetArea, m_layersDock);
splitDockWidget(m_browserDock, m_layersDock, Qt::Vertical);
```

- Browser 加入 `m_docks`、视图 → 面板菜单（放在 `LayersDock` 之前）与 `resetLayout()` 的重新安放列表。
- `applyDefaultDockSizes()` 为左侧两个面板设置 268 逻辑像素宽度；上下比例由 `splitDockWidget` 默认均分。
- `kLayoutStateVersion` 从 1 提升到 2：升级后旧布局失效一次，保证 Browser 出现在默认位置；之后用户的布局正常保存/恢复。
- Browser 不依赖 `AppController`；只向 MainWindow 发事件信号。
- 为便于测试注入配置路径，构造签名为：

```cpp
explicit BrowserDock(QWidget *parent = nullptr,
                     const QString &settingsFile = QString());
```

- 供盘符双击、右键「添加数据库…」与 UI 测试共用的公开入口：

```cpp
void addSqliteDatabase(const QString &path);
```

### 6.2 树结构与懒加载

单列 `QTreeWidget`、隐藏表头、`uniformRowHeights(true)`、`Qt::CustomContextMenu`。根节点固定顺序：

```
<盘符…>
PostgreSQL
SQLite
```

节点类型（内部枚举 `NodeKind`）：`Drive`、`Folder`、`SqliteFile`、`PostgresRoot`、`PostgresConnection`、`Schema`、`Table`、`Field`、`Info`、`Placeholder`、`Error`。

- **盘符**：用 `QStorageInfo::mountedVolumes()` 取 `isValid() && isReady()` 的卷，按根路径排序；若为空回退 `QDir::drives()`。显示根路径；卷名不同时附带卷名。
- **目录懒加载**：`itemExpanded` 时才读取子项；只显示子目录和扩展名大小写不敏感的 `.sqlite/.sqlite3/.db` 文件，目录在前、文件在后，名称排序。
- 读取目录失败时放一个禁用的错误子节点，不弹框。
- 目录双击沿用 `setExpandsOnDoubleClick(true)`；SQLite 文件双击调用与「添加数据库…」相同的入口。
- **SQLite 根**：子节点来自 `BrowserSettings` 的最近路径，最多 20 条，最近添加的在前。文件不存在时显示警告图标与「文件不存在」后缀，节点不可展开，但可右键移除。
- **PostgreSQL 根**：子节点来自保存的连接配置，保持配置顺序；启动时全部折叠，避免自动弹密码。
- **连接节点**：显示连接名称；工具提示 `user@host:port/database`。
- **Schema 节点**：展开连接成功后按实际 schema 生成，仅包含至少有一个空间层的 schema。
- **表节点**：文本为表名；同一表有多个几何列时显示 `表名 [几何列]`。工具提示包含 schema、几何列、CRS、key 与 issue。
- **表展开**：`issue` 非空时直接放错误/说明子节点，不再请求 Provider；否则放「正在加载…」占位并请求字段元数据。
- **字段子节点**（顺序固定）：
  1. `geom : <WkbType> (EPSG:<code> 或 未知 CRS)`，几何图标；
  2. `key : <keyColumn>`，钥匙图标；
  3. 每个属性字段 `name : FieldType`，字段图标。
- 加载失败时用错误子节点显示原因，并写入事件日志。
- 所有图标通过 `app::makeIcon()` 现画，并随 `ThemeManager::themeChanged` 重新生成。

### 6.3 右键菜单与动作

| 节点 | 菜单项 | 行为 |
|------|--------|------|
| 盘符 / 目录 | 刷新 | 清空子节点并重新懒加载 |
| PostgreSQL 根 | 新建连接…、刷新 | 新建对话框；刷新重新读取配置 |
| 连接 | 刷新、编辑连接…、移除连接 | 重新列层；编辑配置；确认后删除配置与内存密码 |
| schema | 刷新 | 重新展开所属连接（沿用当前密码缓存） |
| 表 | 刷新 | 重新加载字段元数据 |
| SQLite 根 | 添加数据库…、刷新 | 文件对话框加入；刷新重新读取最近列表 |
| SQLite 数据库 | 刷新、从列表移除 | 重新列层；仅移除最近记录，不删除文件 |

- 右键菜单通过 `QMenu::exec` 构建，与 `LayersDock` 一致。
- 「移除连接」需要确认框，文案明确「不会删除数据库」。
- 新建/编辑连接成功后写事件日志（Info）；连接/查询失败写 Error。

### 6.4 新建 / 编辑连接对话框

`PostgresConnectionDialog : QDialog`，使用 `QFormLayout`：

| 字段 | 控件 | 规则 |
|------|------|------|
| 连接名称 | `QLineEdit` | 新建时可空；空时在确定时自动生成 `user@host:port/db`，重名追加 ` (2)` |
| 主机 | `QLineEdit` | 默认 `localhost`，必填 |
| 端口 | `QSpinBox` | 1–65535，默认 `5432` |
| 数据库 | `QLineEdit` | 必填 |
| 用户名 | `QLineEdit` | 必填 |
| 密码 | `QLineEdit`（Password echo） | 新建必填；编辑时可空，空表示沿用本次运行的缓存，没有缓存则下次展开时提示 |

- 编辑模式预填除密码外的字段，保留 profile id。
- 新建模式在确定时分配 `QUuid::createUuid().toString(QUuid::WithoutBraces)` 作为 id。
- 构造签名：

```cpp
PostgresConnectionDialog(const BrowserSettings &settings,
                         const PostgresConnectionProfile *existing = nullptr,
                         QWidget *parent = nullptr);
```

- 连接名称大小写不敏感去重；重名时 `QMessageBox::warning` 并聚焦名称框。
- 服务端/端口/数据库/用户名任一变化时，清除该 profile 的内存密码缓存。
- 第一版不提供「测试连接」按钮：确定后立即保存配置、加入树节点并在后台连接；失败保留配置并显示错误，用户可编辑后重试。
- 控件设置 `objectName`（`ConnectionNameEdit`、`HostEdit`、`PortSpin`、`DatabaseEdit`、`UserEdit`、`PasswordEdit`），便于 UI 测试。

### 6.5 密码流程

- 每个 profile 在 `BrowserDock` 内有一份会话密码缓存 `QHash<QString, QString>`（key = profile id）。
- 首次展开连接且缓存为空时，用 `QInputDialog::getText` 以 `QLineEdit::Password` 模式提示；标题/提示包含连接名与 `user@host:port/db`，不包含任何已保存密码。
- 取消 → 收起节点、移除占位，不记错误。
- 连接成功 → 写入会话缓存；认证失败/连接失败 → 清除该 profile 缓存，展开错误子节点并写事件日志，下次展开重新提示。
- 新建连接对话框的密码先随请求使用；列表成功后进入缓存，失败清除。
- 移除连接、修改连接端点、应用退出时清除缓存；缓存永不写入 QSettings。

### 6.6 异步协议

`BrowserWorker : QObject`，在 `BrowserDock` 持有的 `QThread` 中运行。请求/结果都通过 queued signal/slot，带 `quint64 requestId`。

- `BrowserDock` 在 GUI 线程构造时先调用一次 `DataProviderRegistry::instance()`，强制完成内置 Provider/Catalog 的惰性注册，再启动 worker；随后 worker 只做只读分发。

请求类型（`src/app/browser/browserworker.h`）：

```cpp
struct PostgresCatalogRequest {
    QString host;
    int port = 5432;
    QString database;
    QString userName;
    QString password;
};

struct SqliteCatalogRequest {
    QString path;
};

struct TableMetadataRequest {
    QString providerKey;       // "postgresql" | "sqlite"
    QString host;
    int port = 5432;
    QString database;
    QString userName;
    QString password;
    QString path;              // SQLite
    QString schema;            // PostgreSQL
    QString layer;
    QString geometryColumn;
    QString keyColumn;
};

struct BrowserField {
    QString name;
    QString typeName;
};

struct BrowserTableMetadata {
    QVector<BrowserField> fields;
    QString wkbTypeName;
    QString crsAuthId;
    QString error;             // 非空表示失败
};
```

Worker 槽与信号：

```cpp
public slots:
    void listPostgres(quint64 requestId, const PostgresCatalogRequest &request);
    void listSqlite(quint64 requestId, const SqliteCatalogRequest &request);
    void loadTableMetadata(quint64 requestId, const TableMetadataRequest &request);

signals:
    void postgresLayersListed(quint64 requestId,
                              const QVector<core::DataProviderLayerInfo> &layers,
                              const QString &error);
    void sqliteLayersListed(quint64 requestId,
                            const QVector<core::DataProviderLayerInfo> &layers,
                            const QString &error);
    void tableMetadataLoaded(quint64 requestId,
                             const core::DataProviderLayerInfo &layer,
                             const app::BrowserTableMetadata &metadata);
```

- Worker 每次请求创建 Catalog/Provider，完成后立即销毁；不在两次请求间持有数据库连接。
- `loadTableMetadata` 用 `DataProviderRegistry::createProvider()` 创建带 `layer/schema/geometry/key` 的 URI，复制 `fields()` 的 `Field::name()` + `fieldTypeName(Field::type())`、`wkbTypeName(provider->wkbType())`、`crs().authId()`，然后销毁 Provider。
- `BrowserTableMetadata` 同时带回表级 `DataProviderLayerInfo`，用于刷新表节点工具提示。
- 所有自定义类型在 `BrowserDock` 构造时用 `qRegisterMetaType` 注册；请求与结果均可跨线程拷贝。
- 请求串行执行；`BrowserDock` 维护 `QHash<quint64, QTreeWidgetItem *> m_pending`。刷新/重建树前清空该表，旧结果因 requestId 不存在被丢弃。树节点在请求期间不得被外部删除；刷新会主动使旧请求失效。
- `BrowserDock` 析构：断开 worker 信号 → `thread.quit()` → `thread.wait()`；worker 通过 `QThread::finished` → `deleteLater` 释放。PostgreSQL 连接超时为 5 秒，退出最坏等待 5 秒，可接受。

### 6.7 错误处理

- Catalog/Provider 错误统一显示为当前节点的错误子节点，并把可读文本发到事件日志。
- `BrowserDock` 信号：

```cpp
signals:
    void errorOccurred(const QString &message);
    void infoOccurred(const QString &message);
```

MainWindow 将两者分别接到 `addEvent(message, EventKind::Error/Info)`，并更新状态栏；不弹阻塞式错误框（连接对话框的输入校验除外）。
- 典型错误文案：
  - `QPSQL 驱动不可用：请确认 Qt 的 sqldrivers/qsqlpsql 插件与 libpq 在 PATH 中（可设置 OSM_PG_ROOT）`
  - `无法连接 PostgreSQL host:port/db: ...`（沿用 Provider 文案，不含密码）
  - `无法加载 mod_spatialite：请设置 OSM_SPATIALITE_ROOT 或把扩展所在目录加入 PATH`
  - `文件不存在`、`不是 SpatiaLite 空间数据库`、`缺少整数主键或单列整数唯一索引`。

## 7. 持久化与安全

`BrowserSettings` 封装 `QSettings`，构造函数接受可选 INI 文件名（测试注入），为空时使用应用默认 QSettings。

| 键 | 类型 | 内容 |
|----|------|------|
| `browser/postgres/connections` | `QSettings` 数组 | 每项：`id`（QUuid 字符串）、`name`、`host`、`port`、`database`、`username` |
| `browser/sqlite/recent` | `QStringList` | 最近打开的 SQLite 文件绝对路径，去重，最多 20 条，最新在前 |

API：

```cpp
struct PostgresConnectionProfile {
    QString id;
    QString name;
    QString host;
    int port = 5432;
    QString database;
    QString userName;
};

class BrowserSettings {
public:
    explicit BrowserSettings(const QString &iniFile = QString());

    QVector<PostgresConnectionProfile> postgresProfiles() const;
    bool savePostgresProfile(const PostgresConnectionProfile &profile);
    bool removePostgresProfile(const QString &id);
    bool hasPostgresProfileName(const QString &name,
                                const QString &exceptId = QString()) const;

    QStringList recentSqlitePaths() const;
    void addRecentSqlitePath(const QString &path);
    void removeRecentSqlitePath(const QString &path);
};
```

规则：

- 保存 profile 按 id 覆盖，否则追加；保持数组顺序。
- 读取时容忍缺失/类型错误的键：丢弃无效项（缺 id/name/host/database/username，或端口越界），不崩溃。
- `recentSqlitePaths` 去重（Windows 路径大小写不敏感），超过 20 条截断。
- **不写入任何密码字段**；测试会遍历键名断言不存在 `password`。
- 不保存 Browser 的展开状态、选中项与滚动位置。

## 8. 图标

在 `src/app/ui/icons.cpp` 增加 `makeIcon` 分支，沿用 24×24 代码绘制风格：

| key | 用途 |
|-----|------|
| `browser-drive` | 盘符 |
| `browser-folder` | 目录 |
| `browser-sqlite` | SQLite 文件 / 根 |
| `browser-postgres` | PostgreSQL 根 / 连接 |
| `browser-schema` | schema |
| `browser-table` | 空间表 |
| `browser-field` | 属性字段 |
| `browser-geometry` | 几何信息行 |
| `browser-key` | 主键信息行 |
| `browser-error` | 错误/警告节点 |

颜色取自当前主题前景色；`BrowserDock` 连接 `ThemeManager::themeChanged` 刷新全部图标与占位文本。

## 9. 测试计划

### 9.1 单元 / 集成测试

| 测试目标 | 内容 | 条件 |
|----------|------|------|
| `tst_providerregistry`（扩展） | Catalog 工厂按 key 注册/创建；`catalogProviderKeys()` 含 `postgresql/postgres`（以及 SQLite 编译时的 `sqlite`），不含 `memory`；未知 scheme 返回 nullptr + 错误 | 无 |
| `tst_sqlitecatalog`（新增） | 临时 SpatiaLite 库：两个空间表（不同 CRS/几何类型/key 命名）+ 一个普通表 + 一个无整数键空间表；验证只列空间层、每个（表，几何列）一项、CRS/WkbType/key 正确、无键表 issue 非空；不存在的文件返回错误 | `OSM_WB_WITH_SQLITE`；运行时找不到 `mod_spatialite` 时 `QSKIP` |
| `tst_postgrescatalog`（新增） | 用 `OSM_TEST_PG_URI` 建独立 schema：普通空间表、自定义 key 唯一索引表、无整数键表、非空间表；验证 schema/表过滤、key 识别、类型/CRS、issue；结束后删除 schema | 未设置 `OSM_TEST_PG_URI` 时 `QSKIP` |
| `tst_browsersettings`（新增） | 临时 INI：profile 增删改、顺序、重名检测、无效项容错；最近 SQLite 去重/上限/移除；遍历所有键断言无 password | 无 |
| `tst_browser`（新增 UI 冒烟） | offscreen 构建 `BrowserDock`：根节点包含 PostgreSQL 与 SQLite；`addSqliteDatabase(tempFile)` 后 SQLite 根出现该路径且设置已更新；重复添加不产生重复项 | 无；链接 Widgets，使用 `-platform offscreen` |

### 9.2 测试构建

- `tst_sqlitecatalog` 与 `tst_sqliteprovider` 一样链接 `SQLite3::SQLite3`，并复用其建库/加载 SpatiaLite 的测试 harness。
- `tst_browser` 直接编译 `src/app/browser/browsersettings.cpp`、`browserworker.cpp`、`src/app/ui/docks/browserdock.cpp`、`src/app/ui/dialogs/postgresconnectiondialog.cpp`、`src/app/ui/icons.cpp`、`ui/theme.cpp`、`ui/thememanager.cpp`，链接 `osm_core + Qt6::Test + Qt6::Widgets`；构造 `BrowserDock` 时传入临时 INI 路径，避免写入用户真实配置。
- PostgreSQL 测试不修改用户现有 schema；所有对象放在唯一命名的临时 schema 中并在 `cleanupTestCase` 删除。
- 全量 `ctest` 必须保持现有 22 项通过，且新增测试目标全部通过。

### 9.3 手工验收

1. 启动应用：Browser 在左侧上方，图层在下方；两者可拖动/浮动；视图 → 面板可切换；重置布局恢复上下分栏。
2. 展开 C:/D:，逐级浏览目录；双击一个 `.sqlite` 文件，SQLite 根出现该库并展开表。
3. SQLite 根右键添加数据库；移除条目不删除文件；重启后最近列表保留。
4. PostgreSQL 根右键新建连接；输入主机/端口/数据库/用户名/密码；确定后连接并显示 schema/表/字段。
5. 关闭并重启：连接配置仍在，密码未保存；展开时重新提示密码；取消不报错。
6. 编辑连接端点后再次展开会重新提示；移除连接有确认且不删除数据库。
7. 错误路径：错误密码、停止的 PostgreSQL、缺失 SpatiaLite、无整数键表，均在树上显示可读错误并写入事件日志。
8. 切换深浅主题，Browser 图标清晰可见。

## 10. 验收标准

- 上述手工验收全部通过。
- 新增测试与现有测试全绿；PostgreSQL 集成测试在提供 `OSM_TEST_PG_URI` 时实际执行而非跳过。
- 仓库中不存在任何机器相关的绝对路径、密码或连接字符串。
- 不修改用户已有的 PostgreSQL 数据库对象；SQLite 浏览不写入数据库文件。
- Browser 在默认布局、重置布局、旧配置升级三种情况下都可见且位置正确。

## 11. 文件落点

```
src/core/io/provider/
├── DataProviderCatalog.h             新增（接口 + 元数据类型）
├── DataProviderRegistry.h/.cpp       增加 Catalog 工厂注册/创建
├── PostgresDataProvider.h/.cpp       createCatalog + PostgresCatalog
└── SqliteDataProvider.h/.cpp         createCatalog + SqliteCatalog

src/app/browser/
├── browsersettings.h/.cpp            连接配置与最近 SQLite 列表
└── browserworker.h/.cpp              异步 Catalog/Provider 查询

src/app/ui/docks/browserdock.h/.cpp   树、菜单、密码提示、线程生命周期
src/app/ui/dialogs/postgresconnectiondialog.h/.cpp
src/app/ui/icons.cpp                  新增 browser-* 图标
src/app/ui/mainwindow.h/.cpp          停靠面板、布局、事件日志接线
src/app/CMakeLists.txt                新源文件

tests/
├── tst_sqlitecatalog.cpp
├── tst_postgrescatalog.cpp
├── tst_browsersettings.cpp
├── tst_browser.cpp
├── tst_providerregistry.cpp          扩展 Catalog 工厂用例
└── CMakeLists.txt

docs/design/core-library-design.md    provider 目录与状态补充 Catalog
```

## 12. 实施顺序

1. Core：`DataProviderCatalog` + Registry 扩展 + 两个 Catalog 实现；补 `tst_providerregistry`、`tst_sqlitecatalog`、`tst_postgrescatalog`。
2. App 数据层：`BrowserSettings` + `tst_browsersettings`。
3. 异步层：`BrowserWorker` 与请求/结果类型；用 SQLite 临时库验证一次完整请求回路。
4. UI：`PostgresConnectionDialog` + `BrowserDock`（盘符、SQLite、PostgreSQL、错误节点、密码流程）。
5. 集成：MainWindow 默认布局/面板菜单/重置布局/事件日志、图标、布局状态版本提升。
6. 收尾：`tst_browser` 冒烟、全量 ctest、更新 core 设计文档与 README（如涉及构建说明）。

## 13. 风险与处理

| 风险 | 处理 |
|------|------|
| SQLite 只读连接下 SpatiaLite 扩展初始化失败 | 回退 READWRITE，但 Catalog 只执行 SELECT；用临时库测试覆盖两种路径 |
| PostgreSQL 目录查询在大量表时变慢 | 主键/唯一索引批量查询；Catalog 一次性查询；不统计要素数 |
| worker 阻塞退出 | 连接超时固定 5 秒；析构等待线程；不使用无限等待的连接参数 |
| 旧布局让新面板不可见 | 提升 `kLayoutStateVersion`，一次性重置布局 |
| 密码进入日志/配置 | URI 日志强制 `toMaskedString()`；配置测试断言无 password 键；错误文本沿用 Provider 的脱敏实现 |
| 多几何列表歧义 | 每个（表，几何列）单独一项，URI 显式带 `geometry=` |
