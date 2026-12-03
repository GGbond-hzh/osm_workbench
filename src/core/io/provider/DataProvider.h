// ============================================================================
// core/io/provider/DataProvider.h —— 数据提供抽象基类
//
// 职责：屏蔽内存 / SQLite / PostgreSQL 等具体来源，向 VectorLayer 提供
//       schema 元数据、流式读取、CRUD 与事务。
// 设计原则：
//   - core 不出现具体数据源名字，Provider 自己解释 DataSourceURI 的参数；
//   - 常规错误不走异常：方法返回 bool，失败原因用 lastError()；
//   - Provider 是 QObject，只用于信号/线程亲和；数据类仍是值语义；
//   - 每个 Provider 实例绑定创建线程，不做内部加锁；跨线程请各建一个。
// 写操作语义：
//   - addFeatures 成功后把 Provider 分配的 id 写回传入的要素；
//   - 批量写先全量校验，再在事务内应用，失败不留半批数据；
//   - 未知 fid 视为整批失败；
//   - 每次成功的写操作发一次 dataChanged()。
// 生命周期：任何写/事务操作使既有 FeatureIterator 失效；迭代器不得比
//       Provider 活得久。
// ============================================================================

#pragma once

#include "osmcore_export.h"

#include "FeatureIterator.h"
#include "FeatureRequest.h"
#include "data/feature/Feature.h"
#include "data/feature/Fields.h"
#include "data/geometry/CoordinateReferenceSystem.h"
#include "data/geometry/WkbType.h"

#include <QtCore/qflags.h>
#include <QtCore/qhash.h>
#include <QtCore/qlist.h>
#include <QtCore/qobject.h>
#include <QtCore/qrect.h>
#include <QtCore/qstring.h>
#include <QtCore/qvector.h>

namespace core {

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

class OSM_CORE_EXPORT DataProvider : public QObject
{
    Q_OBJECT
public:
    explicit DataProvider(QObject *parent = nullptr);
    ~DataProvider() override;

    /** Provider key（"memory" / "sqlite" / "postgresql"）。 */
    virtual QString name() const = 0;
    /** 人类可读说明（中文）。 */
    virtual QString description() const = 0;
    /** 打开成功且尚未 close()。 */
    virtual bool isValid() const = 0;

    virtual const Fields &fields() const = 0;
    virtual CoordinateReferenceSystem crs() const = 0;
    virtual WkbType wkbType() const = 0;
    virtual DataProviderCapabilities capabilities() const = 0;

    /** 要素总数；失败返回 -1。 */
    virtual qint64 featureCount() = 0;
    /** 数据范围；空图层或失败返回 null QRectF。 */
    virtual QRectF extent() = 0;

    virtual FeatureIterator getFeatures(
        const FeatureRequest &request = FeatureRequest()) = 0;

    /** 成功后就地把 Provider 分配的 id 写回 @a features。 */
    virtual bool addFeatures(QVector<Feature> &features) = 0;
    virtual bool deleteFeatures(const QList<FeatureId> &ids) = 0;
    virtual bool changeAttributeValues(
        const QHash<FeatureId, QHash<int, QVariant>> &changes) = 0;
    virtual bool changeGeometryValues(
        const QHash<FeatureId, Geometry> &geometries) = 0;

    // ---- 事务（默认不支持） ----
    virtual bool beginTransaction();
    virtual bool commitTransaction();
    virtual bool rollbackTransaction();
    virtual bool inTransaction() const;

    virtual void close() = 0;

    /** 最近一次操作的错误；成功操作后会清空。 */
    QString lastError() const { return mLastError; }

signals:
    void dataChanged();

protected:
    void setLastError(const QString &message) { mLastError = message; }
    void clearLastError() { mLastError.clear(); }
    /** 已关闭/无效时设置错误并返回 false；供子类在方法入口调用。 */
    bool ensureOpen();

private:
    QString mLastError;
};

} // namespace core

Q_DECLARE_OPERATORS_FOR_FLAGS(core::DataProviderCapabilities)
