// ============================================================================
// core/io/provider/PostgresDataProvider.h —— PostgreSQL / PostGIS 数据提供实现
//
// 依赖：Qt6::Sql 的 QPSQL 驱动（运行时还需 libpq.dll 与 qsqlpsql 插件）。
// URI：postgresql://user:pass@host:5432/dbname?layer=roads
//        [&schema=public][&key=id][&geometry=geom][&crs=EPSG:4326]
//   - layer 必填；schema 默认 public；只打开已存在的空间表（不建库/建表）；
//   - key 缺省取单列整数主键；也可用 key= 指定，但必须是整数且为主键或
//     单列唯一索引（FeatureId 固定为 qint64）；
//   - geometry 默认取 geometry_columns 中的第一列；
//   - crs 缺省时按 srid 映射为 EPSG:<srid>，srid<=0 时为无效 CRS。
// 安全：错误信息只来自 QSqlError，绝不拼接 URI/密码；日志请用
//       DataSourceURI::toMaskedString()。
// 写操作：批量写在外层无事务时自动包一层事务，已有事务时用 SAVEPOINT
//       保证整批原子性；析构/close() 会移除本实例的 Qt 连接。
// 线程：与其它 Provider 相同，绑定创建线程。
// ============================================================================

#pragma once

#include "osmcore_export.h"

#include "DataProvider.h"

#include <QtCore/qset.h>
#include <QtCore/qstring.h>

#include <memory>

namespace core {

class DataProviderCatalog;
class DataSourceURI;
class PostgresFeatureIteratorBackend;

class OSM_CORE_EXPORT PostgresDataProvider : public DataProvider
{
    Q_OBJECT
public:
    ~PostgresDataProvider() override;

    /** 连接并读取元数据；失败返回 nullptr，原因写入 @a error。 */
    static std::unique_ptr<DataProvider> fromUri(const DataSourceURI &uri,
                                                 QString *error);

    /// 只读目录发现工厂：仅校验 URI 中的数据库名，不建立连接。
    static std::unique_ptr<DataProviderCatalog> createCatalog(const DataSourceURI &uri,
                                                               QString *error);

    QString name() const override { return QStringLiteral("postgresql"); }
    QString description() const override { return QStringLiteral("PostgreSQL / PostGIS 数据源"); }
    bool isValid() const override { return mOpen; }

    const Fields &fields() const override { return mFields; }
    CoordinateReferenceSystem crs() const override { return mCrs; }
    WkbType wkbType() const override { return mWkbType; }
    DataProviderCapabilities capabilities() const override;

    qint64 featureCount() override;
    QRectF extent() override;

    FeatureIterator getFeatures(const FeatureRequest &request = FeatureRequest()) override;

    bool addFeatures(QVector<Feature> &features) override;
    bool deleteFeatures(const QList<FeatureId> &ids) override;
    bool changeAttributeValues(
        const QHash<FeatureId, QHash<int, QVariant>> &changes) override;
    bool changeGeometryValues(const QHash<FeatureId, Geometry> &geometries) override;

    bool beginTransaction() override;
    bool commitTransaction() override;
    bool rollbackTransaction() override;
    bool inTransaction() const override { return mInTransaction; }

    void close() override;

private:
    friend class PostgresFeatureIteratorBackend;

    PostgresDataProvider();

    bool openConnection(const DataSourceURI &uri, QString *error);
    bool loadMetadata(const DataSourceURI &uri, QString *error);
    bool normalizeFeatures(const QVector<Feature> &input,
                           QVector<Feature> *output, QString *error) const;

    // ---- SQL 片段（标识符由 QSqlDriver::escapeIdentifier 转义） ----
    QString qualifiedTable() const;
    QString quotedKey() const;
    QString quotedGeometry() const;
    QString quotedField(int index) const;
    QString geometryWriteExpression() const;

    /** 在一次 SELECT 中找出存在的 id；失败返回 false。 */
    bool fetchExistingIds(const QList<qint64> &ids, QSet<qint64> *existing,
                          QString *error) const;

    /** 自动事务或 SAVEPOINT：批量写的原子作用域。 */
    bool beginWriteScope(bool *autoTransaction, QString *error);
    bool endWriteScope(bool success, bool autoTransaction, QString *error);

    /**
     * 迭代器销毁时回调。QSqlQuery 内部持有 QSqlDriver 指针，而 close() 会
     * removeDatabase()；若还有活着的迭代器就移除连接，查询析构时访问的是已
     * 释放的驱动，表现为 Qt6Sql.dll 里的 0xC0000005（导入完成即闪退）。
     * 因此 close() 在还有迭代器时只标记「待关闭」，等最后一个迭代器销毁后
     * 才真正移除连接。
     */
    void releaseIterator();

    QString mConnectionName;   // 唯一 Qt 连接名；URL 里不出现密码
    QString mSchema;
    QString mTable;
    QString mKeyColumn;
    QString mGeometryColumn;
    Fields mFields;
    CoordinateReferenceSystem mCrs;
    WkbType mWkbType = WkbType::Unknown;
    int mSrid = 0;
    int mActiveIterators = 0;  // 未销毁的 FeatureIterator 数量
    bool mOpen = false;
    bool mInTransaction = false;
    bool mClosePending = false;
};

} // namespace core
