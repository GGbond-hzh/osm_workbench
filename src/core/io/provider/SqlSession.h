// ============================================================================
// core/io/provider/SqlSession.h —— 库级 SQL 会话与建表
//
// 职责：给 Browser 的「执行 SQL」与「新建表格」提供与具体数据库无关的入口。
//       与 DataProvider 的区别在于：DataProvider 面向「一个图层」的元数据与
//       要素读写，SqlSession 面向「整个库」的任意语句。
// 设计：
//   - 会话在 open() 时建立连接，execute() 只跑一条语句；多语句由
//     executeScript() 先用 splitSqlStatements() 拆分再逐条执行；
//   - 结果集有行数上限（kMaxSqlRows），超出时 truncated 为真；
//   - 错误一律走 QString *error，不抛异常；错误文本不得包含密码；
//   - 会话绑定创建线程（SQLite 连接 / QSqlDatabase 连接都不跨线程）。
// ============================================================================

#pragma once

#include "data/geometry/WkbType.h"

#include <QtCore/qstring.h>
#include <QtCore/qstringlist.h>
#include <QtCore/qvariant.h>
#include <QtCore/qvector.h>

#include <memory>

namespace core {

class DataSourceURI;

/** 单条语句的执行结果：查询给出行列，非查询给出影响行数。 */
struct SqlResultSet
{
    QString sql;                            ///< 产生该结果的语句（已去空白）
    QStringList columns;                    ///< 查询列名；非查询为空
    QVector<QVector<QVariant>> rows;        ///< 查询行；最多 kMaxSqlRows 行
    bool truncated = false;                 ///< 是否因行数上限被截断
    qint64 affectedRows = -1;               ///< 非查询语句的影响行数；未知为 -1
    bool isQuery() const { return !columns.isEmpty(); }
};

/** 结果集行数上限：SQL 控制台只用于查看，不做数据导出。 */
inline constexpr int kMaxSqlRows = 1000;

class SqlSession
{
public:
    virtual ~SqlSession();

    /** 按 URI 的 scheme 打开会话；失败返回 nullptr 并写入 @a error。 */
    static std::unique_ptr<SqlSession> open(const DataSourceURI &uri, QString *error);

    virtual QString providerKey() const = 0;
    virtual bool isValid() const = 0;

    /**
     * 执行一条语句。
     * @param result 可为空；非空时查询写入行列、非查询写入影响行数。
     * @return 成功为 true；失败为 false 且 @a error 写入中文原因。
     */
    virtual bool execute(const QString &sql, SqlResultSet *result, QString *error) = 0;

    /** 幂等关闭；关闭后 isValid() 为 false。 */
    virtual void close() = 0;
};

/**
 * 按分号拆分脚本，忽略单引号、双引号、反引号、方括号与 $$…$$ 内的分号，
 * 以及双减号行注释与 C 风格块注释。空语句被丢弃。
 */
QStringList splitSqlStatements(const QString &script);

/**
 * 依次执行脚本中的每条语句，results 按执行顺序追加（可为空）。
 * 任一条失败即停止，error 里带上语句序号，已成功的结果保留在 results 中。
 */
bool executeScript(SqlSession &session, const QString &script,
                   QVector<SqlResultSet> *results, QString *error);

// ---- 建表 ----

/** 建表对话框可选的属性列类型（刻意保持很小的一组，够用即可）。 */
enum class SqlFieldType {
    Text,
    Integer,
    Real,
    Boolean,
    Date,
};

/** 中文显示名（界面下拉框用）。 */
QString sqlFieldTypeName(SqlFieldType type);
/** 校验字段类型名（大小写不敏感）；无法识别返回 false。 */
bool sqlFieldTypeFromName(const QString &name, SqlFieldType *type);

struct TableFieldDefinition
{
    QString name;
    SqlFieldType type = SqlFieldType::Text;
};

struct TableDefinition
{
    QString schema;                                        ///< PostgreSQL schema；SQLite 忽略
    QString name;                                          ///< 表名
    bool spatial = true;                                   ///< 是否创建几何列
    WkbType geometryType = WkbType::Point;                 ///< 几何类型（spatial 为真时有效）
    int srid = 4326;                                       ///< 坐标系 EPSG 码
    QString geometryColumn = QStringLiteral("geom");       ///< 几何列名
    QVector<TableFieldDefinition> fields;                  ///< 属性列（不含主键与几何列）
};

/**
 * 建表：主键列固定名 id；spatial 为真时同时创建几何列（SQLite 走
 * SpatiaLite AddGeometryColumn，PostgreSQL 走 geometry(Type, srid)）。
 * 失败返回 false 并把数据库原文写进 @a error。
 */
bool createTable(const DataSourceURI &uri, const TableDefinition &definition,
                 QString *error);

} // namespace core
