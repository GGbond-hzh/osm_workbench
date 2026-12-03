// ============================================================================
// core/io/provider/MemoryDataProvider.h —— 内存数据提供实现
//
// 职责：用 QVector<Feature> + id 索引承载可编辑的内存图层，作为测试、
//       临时图层与其它 Provider 的对照实现。
// URI（可省略）：memory:?crs=EPSG:4326&geometry=Point
//                     &field=name:String&field=lanes:Int32
//   - field 可重复，格式 name:Type[:length[:precision]]；
//   - 未给出 crs 时 CRS 无效，未给出 geometry 时类型为 Unknown。
// 事务：begin 时对全部要素做深拷贝快照，rollback 恢复；不支持嵌套。
// 线程：与其它 Provider 相同，绑定创建线程。
// ============================================================================

#pragma once

#include "osmcore_export.h"

#include "DataProvider.h"

#include <QtCore/qhash.h>
#include <QtCore/qrect.h>
#include <QtCore/qstringlist.h>
#include <QtCore/qvector.h>

#include <memory>

namespace core {

class DataSourceURI;
class MemoryFeatureIteratorBackend;

class OSM_CORE_EXPORT MemoryDataProvider : public DataProvider
{
    Q_OBJECT
public:
    explicit MemoryDataProvider(const Fields &fields = Fields(),
                                const CoordinateReferenceSystem &crs = CoordinateReferenceSystem(),
                                WkbType wkbType = WkbType::Unknown,
                                QObject *parent = nullptr);

    /** 解析 memory: URI 并创建；失败返回 nullptr，原因写入 @a error。 */
    static std::unique_ptr<DataProvider> fromUri(const DataSourceURI &uri,
                                                 QString *error);

    QString name() const override { return QStringLiteral("memory"); }
    QString description() const override { return QStringLiteral("内存数据源"); }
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
    friend class MemoryFeatureIteratorBackend;

    bool normalizeFeatures(const QVector<Feature> &input,
                           QVector<Feature> *output, QString *error) const;
    void rebuildIndex();
    void invalidateExtent() { mExtentDirty = true; }

    QVector<Feature> mFeatures;
    QHash<qint64, int> mIndex;   // FeatureId.value() → mFeatures 下标
    Fields mFields;
    CoordinateReferenceSystem mCrs;
    WkbType mWkbType = WkbType::Unknown;
    qint64 mNextFid = 1;
    bool mOpen = true;

    bool mInTransaction = false;
    QVector<Feature> mSnapshot;

    bool mExtentDirty = true;
    QRectF mExtent;
};

} // namespace core
