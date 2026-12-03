// ============================================================================
// core/io/provider/SqliteDataProvider.h —— SQLite / SpatiaLite 数据提供实现
//
// 依赖：原生 sqlite3 C API（不经过 Qt6::Sql）+ 运行期加载 mod_spatialite。
// URI：sqlite:///D:/data/city.sqlite?layer=roads
//        [&key=fid][&geometry=geom][&crs=EPSG:4326][&spatialite=D:/QGIS/bin]
//   - layer 必填；必须已存在的 SpatiaLite 空间表（不会自动建库/建表）；
//   - key 默认 "fid"，必须是整数主键或单列整数唯一索引；
//   - geometry 默认取 geometry_columns 中的第一列；
//   - crs 缺省时按 srid 映射为 EPSG:<srid>，srid<=0 时为无效 CRS；
//   - spatialite 可给扩展 DLL 或所在目录；缺省依次读环境变量
//     OSM_SPATIALITE_ROOT，最后按名字 "mod_spatialite" 走 PATH。
// 写操作使用 SAVEPOINT 保证批量原子性，并自然嵌套在外层显式事务中。
// 线程：与其它 Provider 相同，绑定创建线程。
// ============================================================================

#pragma once

#include "osmcore_export.h"

#include "DataProvider.h"

#include <QtCore/qstring.h>
#include <QtCore/qvector.h>

#include <memory>

struct sqlite3;

namespace core {

class DataProviderCatalog;
class DataSourceURI;
class SqliteFeatureIteratorBackend;

class OSM_CORE_EXPORT SqliteDataProvider : public DataProvider
{
    Q_OBJECT
public:
    ~SqliteDataProvider() override;

    /** 打开已有数据库并读取元数据；失败返回 nullptr，原因写入 @a error。 */
    static std::unique_ptr<DataProvider> fromUri(const DataSourceURI &uri,
                                                 QString *error);

    /// 只读目录发现工厂：只校验路径，不打开数据库。
    static std::unique_ptr<DataProviderCatalog> createCatalog(const DataSourceURI &uri,
                                                               QString *error);

    QString name() const override { return QStringLiteral("sqlite"); }
    QString description() const override { return QStringLiteral("SQLite / SpatiaLite 数据源"); }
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
    friend class SqliteFeatureIteratorBackend;

    SqliteDataProvider();

    bool openDatabase(const DataSourceURI &uri, QString *error);
    bool loadSpatialite(const DataSourceURI &uri, QString *error);
    bool loadMetadata(const DataSourceURI &uri, QString *error);
    bool normalizeFeatures(const QVector<Feature> &input,
                           QVector<Feature> *output, QString *error) const;

    sqlite3 *mDb = nullptr;
    QString mPath;
    QString mTable;
    QString mKeyColumn;
    QString mGeometryColumn;
    Fields mFields;
    CoordinateReferenceSystem mCrs;
    WkbType mWkbType = WkbType::Unknown;
    int mSrid = -1;
    bool mOpen = false;
    bool mInTransaction = false;
};

} // namespace core
