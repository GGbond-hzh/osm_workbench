# 数据提供抽象（DataProvider 族）设计与实施计划

> 状态：已实现（2026-10-19；全量测试通过，PostgreSQL 用例由 `OSM_TEST_PG_URI` 控制）
> 日期：2026-10-19
> 分支：`feature/core-gis-library`
> 关联文档：[core 通用 GIS 库设计](../../design/core-library-design.md)

## 1. 目标与范围

在 `src/core/io/provider/` 下落地一整套 QGIS 风格的数据提供抽象，并提供三种可用实现：

| 实现 | 访问方式 | 存储/服务 |
|------|----------|-----------|
| 内存 | 进程内容器 | `QVector<Feature>` + id 索引 |
| SQLite | 原生 sqlite3 C API + SpatiaLite 扩展 | 本地 `.sqlite` 单文件 |
| PostgreSQL | Qt6::Sql（QPSQL 驱动） | PostgreSQL + PostGIS |

本轮同时交付：

- `DataSourceURI`（URL 风格数据源描述与解析）
- `FeatureRequest`（bbox / fid / limit / 不取几何 / 属性子集）
- `FeatureIterator`（值语义、move-only、析构自动关闭的流式迭代器）
- `DataProvider`（QObject 抽象基类，能力标志 + CRUD + 事务 + `lastError()`）
- `DataProviderRegistry`（按 scheme 注册/创建，内置三种实现）
- 三种 Provider 的完整 CRUD + 事务实现
- 单元/集成测试、构建脚本、README 与设计文档同步

不在本轮范围：图层 schema 创建/删除、属性表达式过滤、Provider 动态插件、连接池、坐标系动态转换、空间索引创建、`VectorLayer` / `EditBuffer`（下一批）。

## 2. 已确认的决策（本轮开始前）

| # | 决策点 | 用户选择 |
|---|--------|----------|
| 1 | 数据库访问层 | PostgreSQL 用 **Qt6::Sql（QPSQL）** |
| 2 | SQLite 几何存储 | **SpatiaLite 扩展** |
| 3 | SQLite 访问方式 | 因 Qt6::Sql 无法加载 SpatiaLite，改为 **原生 sqlite3 C API + `mod_spatialite`** |
| 4 | 读写能力 | **完整 CRUD + 事务**，能力用 flag 暴露 |
| 5 | PG 测试策略 | **`OSM_TEST_PG_URI` 环境变量开关**，未设置时自动跳过 |

## 3. 已实测的技术事实

以下均在本机验证过，计划据此设计：

1. Qt 的 `qsqlite.dll` 只导出 `qt_plugin_instance` / `qt_plugin_query_metadata_v2` 两个符号，**不导出任何 `sqlite3_*`**，也没有扩展加载选项 → Qt6::Sql 不能加载 `mod_spatialite.dll`。
2. `D:\QGIS\bin\mod_spatialite.dll`（SpatiaLite 5.1.0）+ `D:\anaconda3\Library\bin\sqlite3.dll`（3.50.4）组合可用；扩展入口为 **`sqlite3_modspatialite_init`**。
3. `AsBinary()` / `ST_AsBinary()` 返回**标准 ISO WKB**（`POINT(1 2)` → `0101000000...`）；内部存储 BLOB 带 MBR 头，不能直接当 WKB 用。写入用 `GeomFromWKB(?, srid)`。
4. SQLite 3.50 + SpatiaLite 5.1 必须 `PRAGMA trusted_schema=ON`，否则插入空间表时报 `unsafe use of GeometryConstraints()`。
5. `geometry_columns.geometry_type` 在 5.1 返回**整数**（2 = LINESTRING），旧版本返回类型名，映射需两者都兼容。
6. 本机 PostgreSQL 18.3 在 5432 运行，PostGIS 3.6.2 已安装；连接需要密码。
7. `mod_spatialite.dll` 依赖 `proj_9.dll`、`geos_c.dll`、`freexl.dll`、`iconv-2.dll`、`libxml2.dll`、`zlib.dll`，均在同一 QGIS bin 目录。
8. SpatiaLite 的 `ST_Intersects(NULL, mbr)` 返回 **-1**，而 SQLite 在 WHERE 中把 -1 当 true；空间条件必须显式写 `= 1`。
9. QPSQL 对 SQL NULL 返回**有类型的 null QVariant**（`isValid()` 仍为 true）；读值前必须按 `isNull()` 归一为无效 QVariant。

## 4. 总体架构

### 4.1 文件布局

```
src/core/io/provider/
├── DataSourceURI.h / .cpp          URL 风格数据源描述
├── FeatureRequest.h                查询请求（header-only 调参器）
├── FeatureIterator.h / .cpp        对外值语义迭代器句柄
├── FeatureIteratorBackend.h        迭代器后端接口（Provider 实现用）
├── DataProvider.h / .cpp           QObject 抽象基类
├── DataProviderRegistry.h / .cpp   注册表 + 内置注册
├── MemoryDataProvider.h / .cpp     内存实现
├── SqliteDataProvider.h / .cpp     原生 sqlite3 + SpatiaLite（条件编译）
└── PostgresDataProvider.h / .cpp   Qt6::Sql / QPSQL（PostGIS）
```

### 4.2 依赖方向

```
DataProvider ──→ FeatureIterator ──→ Feature/Fields/Geometry
      │                │
      ├──→ DataSourceURI
      └──→ DataProviderRegistry（工厂）

MemoryDataProvider / SqliteDataProvider / PostgresDataProvider ──→ DataProvider
```

- 公共头文件不出现 sqlite3 / QSqlQuery 类型：SQLite 只前置声明 `struct sqlite3`，PG 成员只存连接名。
- 仍归属静态库 `osm_core`，命名空间 `core`；Provider 与 OSM 专用代码（`osm::`）互不依赖。

### 4.3 为什么不用插件 DLL

QGIS 用动态插件是为了第三方扩展。本项目当前只有三个内置实现，编译进 `osm_core` + 注册表按 key 创建即可；将来需要插件时，注册表工厂签名不变，只是工厂来源从静态注册改为 DLL 加载。

## 5. 公共 API

### 5.1 DataSourceURI

URL 风格，Provider 解释自己的参数：

```
memory:?crs=EPSG:4326&geometry=Point&field=name:String&field=lanes:Int32
sqlite:///D:/data/city.sqlite?layer=roads&key=fid&geometry=geom
postgresql://user:pass@localhost:5432/osm_test?layer=roads&schema=public&key=id
```

```cpp
class DataSourceURI
{
public:
    DataSourceURI() = default;
    explicit DataSourceURI(const QString &uri);      // 解析失败 isValid()==false

    bool isValid() const;
    QString providerKey() const;                     // scheme，小写
    QString path() const;                            // sqlite 本地路径；其他为空
    QUrl url() const;                                // 密码/主机/端口等原始信息

    bool hasParam(const QString &key) const;
    QString param(const QString &key, const QString &defaultValue = QString()) const;
    QStringList params(const QString &key) const;    // 重复参数按出现顺序
    QStringList paramKeys() const;

    void setProviderKey(const QString &key);
    void setPath(const QString &path);
    void setParam(const QString &key, const QString &value);
    void addParam(const QString &key, const QString &value);

    QString toString() const;                        // 含密码（落盘/传参用）
    QString toMaskedString() const;                  // 密码替换 ***（日志用）
};
```

解析规则：

- 用 `QUrl` 解析；scheme 必须存在且非空。
- 查询参数按 `QUrlQuery::FullyDecoded` 解码，保留重复项与顺序。
- Windows 路径优先 `QUrl::toLocalFile()`；若仍以 `/X:/` 开头则去掉前导 `/`。
- 参数键大小写敏感，文档统一用小写；`providerKey()` 统一小写。

### 5.2 FeatureRequest

```cpp
class FeatureRequest
{
public:
    FeatureRequest &setFilterRect(const QRectF &rect);       // Provider CRS 下的 bbox
    FeatureRequest &setFilterFids(const QList<FeatureId> &fids);
    FeatureRequest &setLimit(int limit);                     // -1 不限；0 立即结束
    FeatureRequest &setNoGeometry(bool noGeometry);
    FeatureRequest &setSubsetOfAttributes(const QVector<int> &indices);
    // 对应 getter + hasXxx()
};
```

- 多个条件之间是 **AND**；`filterRect` 是**精确相交**（不是仅 bbox 粗筛）。
- `subsetOfAttributes` 未选中的属性读出为无效 `QVariant`（NULL）；`fid` 始终有值。
- `noGeometry` 时几何字段为空（null `Geometry`）。
- 请求里没有任何表达式/排序能力，避免把 SQL 方言泄漏到 core。

### 5.3 FeatureIterator / FeatureIteratorBackend

```cpp
class FeatureIteratorBackend
{
public:
    virtual ~FeatureIteratorBackend() = default;
    virtual bool next(Feature &feature) = 0;   // false = 结束或出错
    virtual void close() = 0;
    virtual bool isValid() const = 0;
    virtual QString lastError() const = 0;
};

class FeatureIterator
{
public:
    FeatureIterator() noexcept;                 // 无效迭代器
    ~FeatureIterator();                         // 自动 close
    FeatureIterator(FeatureIterator &&) noexcept;
    FeatureIterator &operator=(FeatureIterator &&) noexcept;
    FeatureIterator(const FeatureIterator &) = delete;
    FeatureIterator &operator=(const FeatureIterator &) = delete;

    bool nextFeature(Feature &feature);         // 成功取到返回 true
    bool isValid() const;
    void close();
    QString lastError() const;

    // 供 Provider 构造；外部不应直接调用
    explicit FeatureIterator(std::unique_ptr<FeatureIteratorBackend> backend);
};
```

- `nextFeature` 返回 `false` 时：`lastError()` 为空表示正常结束，非空表示出错。
- 迭代器不拥有 Provider；**不得比 Provider 活得久**，且任何写操作/事务操作都会使其失效（QGIS 同款约定）。
- 值语义句柄 + move-only，满足决策 3；析构自动 `close()`。

### 5.4 DataProvider

```cpp
enum class DataProviderCapability {
    Read                  = 0x01,
    AddFeatures           = 0x02,
    DeleteFeatures        = 0x04,
    ChangeAttributeValues = 0x08,
    ChangeGeometries      = 0x10,
    Transactions          = 0x20,
    SpatialFilter         = 0x40,
};
Q_DECLARE_FLAGS(DataProviderCapabilities, DataProviderCapability)

class DataProvider : public QObject
{
    Q_OBJECT
public:
    explicit DataProvider(QObject *parent = nullptr);
    ~DataProvider() override;

    virtual QString name() const = 0;                 // "memory" / "sqlite" / "postgresql"
    virtual QString description() const = 0;          // 中文说明
    virtual bool isValid() const = 0;

    virtual const Fields &fields() const = 0;
    virtual CoordinateReferenceSystem crs() const = 0; // 无效 CRS 允许（srid<=0）
    virtual WkbType wkbType() const = 0;
    virtual DataProviderCapabilities capabilities() const = 0;

    virtual qint64 featureCount() = 0;                // 失败 -1
    virtual QRectF extent() = 0;                      // 空/失败返回 null QRectF

    virtual FeatureIterator getFeatures(const FeatureRequest &request = FeatureRequest()) = 0;

    virtual bool addFeatures(QVector<Feature> &features) = 0;   // 成功后就地写入分配 id
    virtual bool deleteFeatures(const QList<FeatureId> &ids) = 0;
    virtual bool changeAttributeValues(
        const QHash<FeatureId, QHash<int, QVariant>> &changes) = 0;
    virtual bool changeGeometryValues(
        const QHash<FeatureId, Geometry> &geometries) = 0;

    virtual bool beginTransaction();                  // 默认返回 false + 不支持
    virtual bool commitTransaction();
    virtual bool rollbackTransaction();
    virtual bool inTransaction() const;

    virtual void close();                             // 幂等；关闭后 isValid()==false

    QString lastError() const;

signals:
    void dataChanged();                               // 任一次成功写操作后发一次

protected:
    void setLastError(const QString &message);
    void clearLastError();
    bool ensureOpen();                                // 已关闭/无效时设置错误并返回 false
};
```

错误约定：

- Provider 方法统一 **返回值 + `lastError()`**；成功时清空错误，失败时写入中文原因。
- 工厂/注册表在“还没有对象可承载错误”时用 `QString *error` 出参。
- 不抛异常。

### 5.5 DataProviderRegistry

```cpp
class DataProviderRegistry
{
public:
    using Factory = std::function<std::unique_ptr<DataProvider>(
        const DataSourceURI &uri, QString *error)>;

    DataProviderRegistry() = default;                  // 空表（测试用）
    static DataProviderRegistry &instance();           // 惰性注册内置 Provider

    bool registerProvider(const QString &key, Factory factory); // 重复 key 覆盖
    bool unregisterProvider(const QString &key);
    bool contains(const QString &key) const;
    QStringList providerKeys() const;                  // 排序

    std::unique_ptr<DataProvider> createProvider(const DataSourceURI &uri,
                                                 QString *error = nullptr) const;

    void registerBuiltinProviders();
};
```

内置 key：`memory`、`postgresql`（别名 `postgres`）、`sqlite`（仅在编译了 SQLite 支持时）。

线程约定：注册只在启动阶段单线程进行；注册完成后的 `createProvider` 只读，可并发调用（只要工厂本身线程安全，内置工厂只在调用线程建对象）。

### 5.6 WkbType 辅助

在 `WkbType.h` 增加纯头文件辅助：

```cpp
QString wkbTypeName(WkbType type);                       // "Point" / "Unknown"
WkbType wkbTypeFromName(const QString &name, bool *ok); // 大小写不敏感，支持 OGC 名
```

供 memory URI 的 `geometry=Point` 与 SQLite `geometry_columns.geometry_type` 映射共用。

## 6. 三种 Provider 的实现方案

### 6.1 MemoryDataProvider

- 构造：`MemoryDataProvider(Fields, CRS, WkbType)`；或 `memory:` URI（用 `field=` / `crs=` / `geometry=` 定义 schema）。
- 存储：`QVector<Feature> mFeatures` + `QHash<qint64,int> mIndex`；id 从 1 开始递增。
- 迭代：后端保存 Provider 指针、请求、当前索引；按条件逐个过滤并复制到输出（几何深拷贝）。
- 空间过滤：用 `Geometry::intersects()`（GEOS）；没有 GEOS 时退化为 `boundingBox().intersects()` 粗筛。
- 事务：`begin` 时做一次全量快照（Feature 深拷贝），`rollback` 恢复；不支持嵌套。
- 能力：全部。

### 6.2 SqliteDataProvider（原生 sqlite3 + SpatiaLite）

打开与扩展：

1. `sqlite3_open_v2(path, &db, SQLITE_OPEN_READWRITE, ...)`（**不自动建库**，文件不存在即报错）。
2. `sqlite3_busy_timeout(db, 5000)`。
3. 扩展路径解析顺序：URI `spatialite=<文件或目录>` → 环境变量 `OSM_SPATIALITE_ROOT` → `mod_spatialite`（走 PATH）。
   入口固定 `sqlite3_modspatialite_init`；失败时把 `sqlite3_errmsg` 写进错误。
4. `PRAGMA trusted_schema=ON`（SpatiaLite 5.1 + 新 SQLite 必需）。
5. 校验 `SELECT spatialite_version()`。

元数据：

- `layer` 参数必填；表必须存在。
- 从 `geometry_columns` 读 `f_geometry_column` / `geometry_type` / `srid`；多几何列时用 URI `geometry=` 指定，否则取第一列。不是 SpatiaLite 空间表 → invalid。
- `geometry_type` 同时兼容整数码（0..7）与类型名；`Z/M` 后缀忽略，归到基础类型。
- 主键：URI `key=`，默认 `fid`；通过 `PRAGMA table_info` 与 `PRAGMA index_list` 验证它是整数主键或整数唯一列。**没有可用主键 → Provider 无效**（本轮不支持无主键/视图，见第 12 节）。
- 属性列：`PRAGMA table_info` 中除几何列与主键外的列，保持 cid 顺序；类型按声明类型映射：

| 声明类型包含 | FieldType |
|--------------|-----------|
| BOOL | Bool |
| INT | Int64 |
| REAL/FLOA/DOUB/NUMERIC/DECIMAL | Double |
| DATETIME/TIMESTAMP | DateTime |
| DATE | Date |
| TIME | Time |
| BLOB/BINARY | Blob |
| 其他 | String |

SQL 与绑定：

- 标识符一律双引号转义（内部 `"` 翻倍）。
- 读取几何：`AsBinary("geom")` → `Geometry::fromWkb`。
- 写入几何：`GeomFromWKB(?, srid)`；空几何直接绑 `NULL`。srid<=0 时传 `-1`。
- 空间过滤：`ST_Intersects("geom", BuildMbr(?, ?, ?, ?, srid)) = 1`；srid<=0 用 4 参数版本。必须显式 `= 1`（见第 3 节第 8 条）。
- fid 过滤：`"key" IN (?, ?, ...)`；limit 用整数字面量（已校验为 int）。
- 批量写统一用 `SAVEPOINT osm_wb_write` 包一层：成功 `RELEASE`，失败 `ROLLBACK TO` + `RELEASE`；显式事务（`BEGIN IMMEDIATE`）内也不会破坏外层。
- 绑定按 FieldType：NULL / int64 / double / UTF-8 文本 / blob / 日期时间 ISO 文本；读取后统一走 `Fields::convertValue` 做类型归一与 NULL 约定。

### 6.3 PostgresDataProvider（Qt6::Sql / QPSQL + PostGIS）

连接：

- `QSqlDatabase::addDatabase("QPSQL", 唯一连接名)`；host/port/database/user/password 来自 URI；`connect_timeout=5`。
- 连接失败 → Provider 无效，错误取自 `QSqlError::text()`（绝不回显密码）。
- 析构/`close()` 时先销毁所有 `QSqlQuery`，再 `QSqlDatabase::removeDatabase()`。

元数据：

- `layer` 必填，`schema` 默认 `public`。
- 从 `geometry_columns`（按 `f_table_schema`/`f_table_name`）读几何列与 srid；多列用 `geometry=` 指定。
- 主键：URI `key=`，否则查 `information_schema` 的单列整数主键；`key=` 指定的列也必须是主键或唯一约束。**要求 int2/int4/int8**（FeatureId 是 qint64）；文本/UUID/复合主键 → invalid。
- 属性列来自 `information_schema.columns`，按 `ordinal_position` 排序；排除主键与几何列。
- 类型映射：bool→Bool；int2/int4→Int32；int8→Int64；float4/float8/numeric→Double；date→Date；timestamp/timestamptz→DateTime；time/timetz→Time；bytea→Blob；字符类型→String；其他→String。
- 长度/精度取自 `character_maximum_length` / `numeric_precision` / `numeric_scale`。

SQL：

- SELECT 对属性列显式 cast（`::text` / `::integer` / `::bigint` / `::double precision` / `::boolean` / `::date` / `::timestamp` / `::time` / `::bytea`），保证 QVariant 类型稳定。读值前按 `isNull()` 把 SQL NULL 归一为无效 QVariant（见第 3 节第 9 条）。
- 几何：`ST_AsBinary("geom")`（ISO WKB）。
- 写入：`ST_GeomFromWKB(?::bytea, srid)`；srid<=0 用单参数版本；空几何写 `NULL`。
- 空间过滤：`ST_Intersects("geom", ST_MakeEnvelope(?, ?, ?, ?, srid))`；srid=0 用 4 参数版本。
- 新增：`INSERT ... RETURNING "key"` 取回 Provider 分配的 id（要求主键有默认值，如 serial/identity）。
- 批量写：外层无事务时自动 `QSqlDatabase::transaction()` / `commit()`，失败 `rollback()`；已有事务时用 `SAVEPOINT osm_wb_write` 保证整批原子。
- 标识符用 `QSqlDriver::escapeIdentifier()`。

### 6.4 三种实现共同遵守的语义

1. **attribute 数量**：多于 `fields().count()` → 报错且整批不生效；少于则缺失项为 NULL。
2. **写值归一**：写属性前统一走 `Fields::convertValue`（类型转换失败 → 报错；空字符串 → NULL）。
3. **读值归一**：SQL NULL → 无效 QVariant；读取转换失败 → 迭代器置错并停止，不静默丢数据。
4. **批量原子性**：`addFeatures` / `deleteFeatures` / `change*Values` 先全量校验，再在一个事务内应用；中途失败回滚，不留下半批数据。
5. **未知 fid**：任一 id 不存在 → 整批失败，不做部分删除/更新。
6. **事务**：不支持嵌套；未开启事务时批量写自动包一层，开启后参与外层事务。
7. **信号**：每次成功的写操作发一次 `dataChanged()`（批量只发一次）。
8. **线程**：Provider 与迭代器都绑定创建线程，不做内部加锁；跨线程请每线程各建一个 Provider（QGIS 惯例）。
9. **CRS**：Provider 只报告元数据 CRS，不做转换；`filterRect` 必须使用 Provider CRS。
10. **生命周期**：迭代器不得比 Provider 活得久；任何写/事务操作使既有迭代器失效。

## 7. 构建与运行环境

### 7.1 CMake

- 顶层 `find_package(Qt6 ... COMPONENTS ... Sql)`；`osm_core` `PUBLIC` 链接 `Qt6::Sql`。
- SQLite 开发文件按 GEOS 同款“环境变量 + 兜底查找”模式：

```cmake
if(DEFINED ENV{OSM_SQLITE_ROOT})
    file(TO_CMAKE_PATH "$ENV{OSM_SQLITE_ROOT}" _osm_sqlite_root)
endif()
find_path(SQLITE3_INCLUDE_DIR sqlite3.h HINTS "${_osm_sqlite_root}/include")
find_library(SQLITE3_LIBRARY NAMES sqlite3 HINTS "${_osm_sqlite_root}/lib")
# 找到则创建 SQLite::SQLite3 导入目标，OSM_WB_WITH_SQLITE=TRUE
```

- `OSM_WB_WITH_SQLITE` 为真时编译 `SqliteDataProvider.cpp`，并给 `osm_core` 加 `OSM_WB_HAVE_SQLITE`（PUBLIC）。
- 未找到 sqlite3 开发文件时：不编译 SQLite Provider，注册表不注册 `sqlite`，测试自动跳过；其余功能不受影响。
- PostgreSQL Provider 始终编译（Qt6::Sql 是标准组件）。

### 7.2 新增环境变量（仓库不保存机器路径）

| 变量 | 用途 | 本机示例 |
|------|------|----------|
| `OSM_SQLITE_ROOT` | sqlite3 头文件/导入库/DLL | `D:\anaconda3\Library` |
| `OSM_SPATIALITE_ROOT` | `mod_spatialite.dll` 及其依赖目录 | `D:\QGIS\bin` |
| `OSM_PG_ROOT` | `libpq.dll` 所在目录（qsqlpsql 运行时依赖） | `D:\PostgreSQL` |
| `OSM_TEST_PG_URI` | 仅测试用；未设置时 PG 用例跳过 | `postgresql://user:pass@localhost:5432/osm_test` |

同步更新：

- `scripts/env.bat` / `scripts/run.bat`：PATH 追加 `%OSM_SQLITE_ROOT%\bin`、`%OSM_SPATIALITE_ROOT%`、`%OSM_PG_ROOT%\bin`。
- `.vscode/launch.json`：同上（用 `${env:...}`，变量未定义时保持原样即可）。
- `tests/CMakeLists.txt`：测试进程 PATH 追加同样目录（仅当变量已定义）。
- `README.md`：新增环境变量说明与 SpatiaLite/PG 依赖说明。

### 7.3 DLL 冲突风险

`mod_spatialite.dll` 依赖 `geos_c.dll`。本进程同时也加载 `OSM_GEOS_ROOT` 的 GEOS。Windows 按模块名解析，先加载者生效。若 QGIS 的 SpatiaLite 依赖的 GEOS 符号在项目 GEOS 中不存在，扩展会加载失败。

对策：SQLite 集成测试必须真实加载扩展；若失败，文档给出两条出路（改用与 `mod_spatialite` 配套的 GEOS 目录，或自编译 SpatiaLite）。不把该风险留到用户现场才暴露。

## 8. 测试计划

新增 5 个测试目标（现有 13 个，目标 18 个）：

| 测试 | 内容 | 开关 |
|------|------|------|
| `tst_datasourceuri` | 三种 URI 解析、Windows 路径、重复参数、百分号解码、掩码、非法输入 | 始终 |
| `tst_memoryprovider` | 元数据、id 分配、迭代与全部过滤组合、CRUD、事务回滚/提交、NULL/空串、错误路径、`dataChanged` | 始终 |
| `tst_providerregistry` | 内置 key、别名、覆盖注册、未知 scheme、工厂失败错误 | 始终 |
| `tst_sqliteprovider` | 建临时 SpatiaLite 库 → 打开、元数据、迭代、空间/fid/limit 过滤、CRUD、事务回滚/提交、关闭重开持久化、空几何、错误表/列 | `OSM_WB_WITH_SQLITE`；运行时 mod_spatialite 不可用则 `QSKIP` |
| `tst_postgresprovider` | 建唯一 schema/表 + PostGIS → 元数据、迭代、空间过滤、CRUD、事务、清理 | 编译始终；`OSM_TEST_PG_URI` 未设置则 `QSKIP` |

SQLite 测试直接用 sqlite3 API 建库（`InitSpatialMetadata` + `CREATE TABLE` + `AddGeometryColumn`），因为本轮 Provider 不负责建 schema；测试目标单独链接 `SQLite::SQLite3` 以拿到头文件。

验收命令：

```bash
cmake --preset vs2022
cmake --build --preset vs2022-debug
ctest --preset vs2022-debug --output-on-failure
```

要求：无 PG URI 时 17 通过 + 1 跳过；设置 `OSM_TEST_PG_URI` 后 18 全通过。

## 9. 实施阶段与验收标准

> 顺序按依赖关系微调（DataSourceURI 先于 Registry），与最初“FeatureIterator → DataProvider → …”的类序不同，理由是被依赖者先落地。

| 阶段 | 内容 | 验收 |
|------|------|------|
| 0 | 构建管线：Qt Sql、SQLite 探测、PATH/脚本/README | 配置成功；未装 SQLite 时也能完整构建 |
| 1 | `WkbType` 辅助 + `DataSourceURI` + 测试 | `tst_datasourceuri` 通过 |
| 2 | `FeatureRequest`、`FeatureIterator(+Backend)`、`DataProvider` 基类 | 编译通过；基类默认事务返回“不支持” |
| 3 | `MemoryDataProvider` + `tst_memoryprovider` | 内存 Provider 全功能测试通过 |
| 4 | `DataProviderRegistry` + 内置注册 + 测试 | `tst_providerregistry` 通过 |
| 5 | `SqliteDataProvider` + `tst_sqliteprovider` | 真实 SpatiaLite 下 CRUD/过滤/事务全通过 |
| 6 | `PostgresDataProvider` + `tst_postgresprovider` | 无 URI 时跳过；有 URI 时全通过 |
| 7 | 文档（设计文档进度表、README、环境变量）+ 全量构建测试 | 18/18（含跳过规则）；无回归 |

每个阶段结束跑一次对应测试；阶段 5、6 完成后各提交一次（经你同意后再提交）。

## 10. 风险与对策

| 风险 | 影响 | 对策 |
|------|------|------|
| `mod_spatialite` 与项目 GEOS 的 DLL 绑定冲突 | SQLite Provider 加载失败 | 阶段 5 首个用例即真实加载；失败时调整 PATH 顺序或改用配套 GEOS；文档写明 |
| `qsqlpsql` 依赖的 `libpq.dll` 找不到 | PG Provider 报 "Driver not loaded" | `OSM_PG_ROOT\bin` 注入 PATH；错误信息明确提示 |
| PostgreSQL 18 的 libpq 与 Qt 插件 ABI 不匹配 | 连接失败 | 集成测试验证；必要时改用兼容的 libpq 版本 |
| QUrl 对 Windows 盘符路径的解析差异 | SQLite 路径错误 | `toLocalFile()` + 前导 `/` 兜底；专项测试 |
| SpatiaLite 旧版本 `AsBinary` 格式差异 | 几何解析失败 | 要求 SpatiaLite ≥ 4.x；读取失败时报错并提示版本 |
| `trusted_schema=ON` 降低 SQLite 安全检查 | 仅对不可信库有风险 | 只在本地/可信数据源使用；文档注明 |
| 空字符串→NULL 的既有约定丢失 `''` | 业务语义损失 | 遵循项目既有约定并在文档中显式提示 |
| 无主键表/视图无法读取 | 部分数据源不可用 | 本轮明确报错；将来可加只读合成 id |

## 11. 明确不做

- 建库/建表/建空间索引/删除图层（`InitSpatialMetadata`、`AddGeometryColumn`、`CREATE SPATIAL INDEX`）。
- 属性表达式过滤、排序、聚合。
- 坐标系动态转换（`filterRect` 直接用 Provider CRS）。
- 字符串/UUID 主键（`FeatureId` 固定 qint64）。
- 连接池、并行迭代、跨线程 Provider。
- 动态插件加载、`VectorLayer` / `EditBuffer`。
- 网络数据源（WFS/OGR）。

## 12. 我已代你决定、请在审核时确认的事项

1. **URI 采用 URL 风格 + 查询参数**（而非 QGIS 的 `key=value` 连接串）。
2. **memory URI 用 `field=name:Type[:length[:precision]]` 定义 schema**，`crs=`、`geometry=` 可选。
3. **SQLite/PG 都要求可用主键**（SQLite `fid` 或 `key=`；PG 单列整数主键或 `key=`），否则 Provider 直接判为无效，不支持无主键只读。
4. **Provider 不做 schema 创建**，只打开已存在的空间表。
5. **批量写默认原子**（自动事务），未知 fid 视为整批失败。
6. **读值转换失败即停止迭代并报错**，不静默返回 NULL。
7. **SQLite 打开时强制 `PRAGMA trusted_schema=ON`**。
8. **内存 Provider 的 id 从 1 开始**。
9. **注册表重复 key 覆盖**，别名 `postgres` 指向 `postgresql`。
10. **Provider 全部继续放在 `osm_core` 静态库内**，暂不拆独立库/插件。

## 13. 审核通过后的下一步

按第 9 节阶段 0 开始实施；每阶段结束运行测试并汇报。若你对第 12 节任一项有不同意见，请直接指出，我会先改计划再动代码。
