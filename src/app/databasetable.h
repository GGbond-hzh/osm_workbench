// ============================================================================
// app/databasetable.h —— 一张数据库表的引用（浏览器 ⇄ 图层 ⇄ 对话框共用）
//
// 职责：把「哪台库、哪个 schema、哪张表、哪个几何列」打包成一个可序列化值，
//       供右键菜单、拖放载荷、异步加载与测试复用。
// 设计：
//   - 含密码：只在本进程内传递（拖放事务、worker 请求），不落盘、不写日志；
//     sourceText() 提供不含密码的展示文本；
//   - 含目录信息（spatial / issue / wkbTypeName / crsAuthId）：拖放后无需重新
//     查目录即可判断「能不能导入」，不支持时能立刻弹窗说明原因；
//   - 序列化为 JSON（自定义 MIME），字段缺失或类型不符即视为损坏载荷。
// ============================================================================

#pragma once

#include "io/provider/DataSourceURI.h"

#include <QtCore/qbytearray.h>
#include <QtCore/qmetatype.h>
#include <QtCore/qstring.h>

QT_BEGIN_NAMESPACE
class QMimeData;
QT_END_NAMESPACE

namespace app {

/** 拖放载荷的自定义 MIME（与 OSM 文件拖放的 MIME 并存，互不影响）。 */
inline constexpr char kDatabaseTableMimeType[] =
    "application/x-osm-workbench-database-table";

struct DatabaseTable
{
    // ---- 连接 ----
    QString providerKey;      ///< "sqlite" / "postgresql"
    QString host;
    int port = 5432;
    QString database;
    QString userName;
    QString password;         ///< 仅进程内传递
    QString path;             ///< SQLite 文件路径

    // ---- 表定位 ----
    QString schema;           ///< PostgreSQL schema；SQLite 为空
    QString name;             ///< 表名
    QString geometryColumn;
    QString keyColumn;

    // ---- 目录信息（导入前校验用）----
    bool spatial = true;      ///< false = 普通属性表，不可导入
    QString wkbTypeName;      ///< "Point" / "MultiPolygon" / "Unknown"
    QString crsAuthId;        ///< "EPSG:4326"；空表示未声明
    QString issue;            ///< 非空 = 该表无法作为图层打开的原因

    /** schema.table（PostgreSQL）或 table（SQLite）。 */
    QString displayName() const;
    /** 不带密码的数据源说明，用于 tooltip / 状态栏。 */
    QString sourceText() const;
    /** 图层唯一 id：同一张表的同一几何列重复导入时覆盖旧图层。 */
    QString layerId() const;

    QByteArray toJson() const;
    /** 解析失败返回 false 并写入 @a error（用于拖放载荷校验）。 */
    static bool fromJson(const QByteArray &json, DatabaseTable *table,
                         QString *error = nullptr);
};

QMimeData *createDatabaseTableMimeData(const DatabaseTable &table);
bool isDatabaseTableMime(const QMimeData *mime);
bool databaseTableFromMimeData(const QMimeData *mime, DatabaseTable *table);

/** 该表对应的 DataSourceURI（layer/schema/geometry/key 参数已填好）。 */
core::DataSourceURI dataSourceUri(const DatabaseTable &table);

} // namespace app

Q_DECLARE_METATYPE(app::DatabaseTable)
