// ============================================================================
// io/format/navdatabase.h —— 导航数据 SQLite 导出与 PostgreSQL 导入
// 所属：src/core/io/format（osm_core 静态库）
//
// 作用：把已经规范化的 NavDataset 写入关系数据库。SQLite 与 PostgreSQL
//       使用同一套表结构，保留道路等级、道路点序列、节点邻接关系和 POI；
//       不写入面状要素。SQLite 产物是可独立分发的数据库文件，PostgreSQL
//       导入到指定 schema，默认 osmnav。
// 思路：路网拆成 roads / road_points / road_adjacency 三张表。相邻道路点
//       根据 direction 生成有向边，因此导航端可以直接做节点邻接查询。
//       POI 存为点表；名称索引是无向检索的辅助表。
// 调用：ExportWorker、GUI 的 SQLite/PostgreSQL 导航导出与数据库测试。
// ============================================================================

#pragma once

#include "io/format/navdata.h"

#include <QString>

#include <atomic>
#include <functional>

namespace osm::nav {

struct PostgresImportOptions
{
    QString host = QStringLiteral("localhost");
    int port = 5432;
    QString database;
    QString userName;
    QString password;
    QString schema = QStringLiteral("osmnav");
};

struct NavDatabaseReport
{
    qint64 roads = 0;
    qint64 roadPoints = 0;
    qint64 adjacencyEdges = 0;
    qint64 pois = 0;
    qint64 nodes = 0;
    qint64 nameRefs = 0;
};

/** 导出为独立 SQLite 文件；成功后原子替换目标文件。 */
bool exportNavToSqlite(const NavDataset &data, const QString &path,
                       NavDatabaseReport *report = nullptr, QString *error = nullptr,
                       std::function<void(double)> progress = {},
                       std::atomic_bool *cancel = nullptr);

/** 导入 PostgreSQL 指定 schema；同名导航表会先清空再写入。 */
bool importNavToPostgres(const NavDataset &data, const PostgresImportOptions &options,
                         NavDatabaseReport *report = nullptr, QString *error = nullptr,
                         std::function<void(double)> progress = {},
                         std::atomic_bool *cancel = nullptr);

} // namespace osm::nav
