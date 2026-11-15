// ============================================================================
// projectfile.h —— 工程文件（.osmwp）的读写：只存配置，不存原始数据
// 所属：src/core/io/format（osm_core，无 GUI 依赖）
//
// 作用：定义「工程文件」这一层的格式与读写接口。工程文件保存的是工作区的
//       *配置*：有哪些数据源（路径）、哪个在前、各自是否显示、显示哪些要素
//       类型、当前选中的是哪一个。**不保存任何 OSM 要素**——几何、标签、统计
//       一律在打开工程时按路径重新解析，因此工程文件通常只有几 KB，也不会
//       因为源文件更新而过期。
// 思路：
//   · 容器用 JSON（UTF-8、无 BOM、缩进 2 空格）：可读、可 diff、可手改，出错时
//     能给出具体位置；若日后性能成为问题再引入二进制变体，届时靠 formatVersion
//     分派，不影响已有文件。
//   · 路径优先存相对工程文件的相对路径，同时留 absolutePath 兜底：整个数据目录
//     连同工程文件一起搬走仍然能打开，工程文件单独挪走也还有一次机会。
//   · formatVersion 是硬门槛（更高版本只告警、不报错，尽量读；更低版本拒绝），
//     format 字段用于识别「这是不是本程序的工程文件」，防止误开任意 .json。
//   · 解析不做任何 Windows 专有假设：路径一律用 '/'，由 QDir 负责转换。
// 调用：src/app/ui/mainwindow.cpp（打开/保存工程）；tests/tst_projectfile.cpp。
// 格式说明：docs/design/project-file-format.md
// ============================================================================

#pragma once

#include <QJsonObject>
#include <QString>
#include <QStringList>
#include <QVector>

#include "algo/qa/qualityscore.h"

namespace osm::project {

// 工程文件扩展名（不含点）。取 osm_workbench 的缩写，和 .osmx 数据格式区分开：
//   .osm / .pbf  —— OSM 原始数据
//   .osmx        —— 本工程的二进制中间格式（含数据）
//   .osmwp       —— 工程文件（只含配置）
inline constexpr char kExtension[] = "osmwp";
// 文件类型标识，写在 JSON 的 format 字段里
inline constexpr char kFormatId[] = "osm-workbench-project";
// 当前支持的格式版本：
//   v1 —— 只有本地 OSM 文件图层；
//   v2 —— 增加数据库图层（kind = "database"），并为图层引入可选的 id。
// 新增字段不改版本号（旧版本读会忽略未知字段）；新增图层类型属于语义扩展，
// 因此递增到 2：v1 程序读 v2 工程时会因为不认识 kind 而跳过数据库图层，
// 靠版本号告警能解释这件事。
inline constexpr int kFormatVersion = 2;
// 单个图层条目的类型标识
inline constexpr char kLayerKindOsmFile[] = "osm-file";
/** 数据库表图层：只存连接参数与表名，密码永远不写进工程文件。 */
inline constexpr char kLayerKindDatabase[] = "database";

/**
 * 数据库表数据源（对应 app::DatabaseTable 的可落盘子集）。
 *
 * 刻意不含密码：工程文件是明文 JSON、会被拷来拷去，密码只能在打开工程时
 * 由用户输入（见 DatabaseConnectDialog）。SQLite 的文件路径不放这里，而是
 * 复用 Layer::path / absolutePath，与 OSM 文件图层共享同一套相对路径逻辑。
 */
struct DatabaseSource
{
    QString provider;        ///< "postgresql" / "sqlite"
    QString host;
    int port = 5432;
    QString database;
    QString userName;
    QString schema;          ///< PostgreSQL schema；SQLite 为空
    QString table;           ///< 表名
    QString geometryColumn;
    QString keyColumn;
    QString crsAuthId;       ///< "EPSG:4326"；打开时据此判断能否直接导入

    bool isSqlite() const { return provider == QLatin1String("sqlite"); }
    bool isValid() const { return !provider.isEmpty() && !table.isEmpty(); }
    /** 需要用户输入密码的连接（SQLite 不需要）。 */
    bool needsPassword() const { return isValid() && !isSqlite(); }
};

/** 一个数据源图层：只有路径与显示配置，没有任何要素数据。 */
struct Layer
{
    /** kLayerKindOsmFile 或 kLayerKindDatabase。 */
    QString kind = QLatin1String(kLayerKindOsmFile);
    /**
     * 可选稳定标识。数据库图层用它（形如 "db:postgresql|…|public.roads|geom"），
     * 因为这类图层没有文件路径可当键；本地文件图层留空，键即 path。
     */
    QString id;
    /** 相对工程文件的路径（分隔符为 '/'）；跨盘符时退化为绝对路径。 */
    QString path;
    /** 保存时的绝对路径，作为「工程文件被单独移动」时的定位兜底。 */
    QString absolutePath;
    bool visible = true;
    /** 三类 OSM 要素的图层内显隐，对应 FileLayer::elements 的三个位。 */
    bool nodes = true;
    bool ways = true;
    bool relations = true;
    /** kind == database 时有意义。 */
    DatabaseSource database;
    /** File-layer scoring configuration only; scores and evaluation times are not persisted. */
    qa::QualityOptions qualityOptions;
    /**
     * 图层的符号系统（app::LayerStyle::toJson() 的原样副本）。
     * core 层不认识样式的语义，只负责把这棵 JSON 搬进搬出；空对象表示「用内置
     * 默认样式」，旧版本程序读到未知字段会忽略，不影响其它图层。
     */
    QJsonObject style;

    bool isDatabase() const { return kind == QLatin1String(kLayerKindDatabase); }
    /** 工程内唯一键：数据库图层用 id，文件图层用 path。 */
    QString key() const { return id.isEmpty() ? path : id; }
};

/** 工程内容（与磁盘上的 JSON 一一对应）。 */
struct Project
{
    /** 当前选中的图层，值是某个 Layer::path；空表示没有选中项。 */
    QString activeLayer;
    QVector<Layer> layers;
    /** 保存时间（ISO 8601，带时区偏移），仅作提示，读取时不做校验。 */
    QString savedAt;
    /** 写出该文件时的程序版本，便于排查「新版本存的工程」。 */
    QString applicationVersion;
};

/** read() 的结果：error 非空即失败；warnings 是可加载但需要注意的情况。 */
struct LoadResult
{
    Project project;
    QString error;
    QStringList warnings;

    bool ok() const { return error.isEmpty(); }
};

/** 按扩展名判断（大小写不敏感，不读文件内容）。 */
bool isProjectPath(const QString &path);

/** 文件对话框用的过滤器文本，集中在一处避免各处写法不一致。 */
QString projectFilter();
/** 工程文件的标准扩展名（含点）：".osmwp"。 */
QString projectSuffix();

/** 读取工程文件；失败时 error 是可直接展示给用户的中文原因。 */
LoadResult read(const QString &filePath);

/** 原子写出（QSaveFile：写临时文件 + rename，失败不留半个文件）。 */
bool write(const QString &filePath, const Project &project, QString *error = nullptr);

/**
 * 把图层条目解析成磁盘上真实存在的路径。
 * 查找顺序：工程目录 + path（相对时）→ absolutePath → path 本身（绝对时）。
 * @param attempted 可选输出：首选候选的绝对路径，供「文件不存在」提示使用。
 * @return 找到的绝对路径；都没找到返回空字符串。
 */
QString resolveLayerPath(const QString &projectFilePath, const Layer &layer,
                         QString *attempted = nullptr);

/** 由绝对路径生成图层条目，负责计算相对路径与分隔符规范化。 */
Layer makeLayer(const QString &projectFilePath, const QString &absoluteLayerPath,
                bool visible = true, bool nodes = true, bool ways = true, bool relations = true);

/**
 * 由数据库表信息生成图层条目。
 * @param source          连接参数与表定位（不含密码）
 * @param id              app::DatabaseTable::layerId()，打开工程时用它回查图层
 * @param sqliteAbsPath   仅 SQLite 需要：数据库文件的绝对路径，按与 OSM 文件相同的
 *                        规则换算成相对工程文件的路径
 */
Layer makeDatabaseLayer(const QString &projectFilePath, const DatabaseSource &source,
                        const QString &id, const QString &sqliteAbsPath = {},
                        bool visible = true);

} // namespace osm::project
