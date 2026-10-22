// ============================================================================
// core/io/provider/MemoryDataProvider.cpp —— 内存 Provider 实现
// 说明见 MemoryDataProvider.h。非平凡点：批量写先校验后应用、事务用全量
// 深拷贝快照、空间过滤用 GEOS（无 GEOS 时退化为 bbox 粗筛）。
// ============================================================================

#include "io/provider/MemoryDataProvider.h"

#include "io/provider/DataSourceURI.h"

#include <QtCore/qset.h>

#include <utility>

namespace core {

namespace {

QString number(double value)
{
    return QString::number(value, 'g', 17);
}

} // namespace

class MemoryFeatureIteratorBackend : public FeatureIteratorBackend
{
public:
    MemoryFeatureIteratorBackend(const MemoryDataProvider *provider,
                                 const FeatureRequest &request,
                                 const QString &openError)
        : mProvider(provider)
        , mRequest(request)
        , mRect(request.hasFilterRect() ? request.filterRect().normalized() : QRectF())
    {
        if (!openError.isEmpty()) {
            mValid = false;
            mError = openError;
            return;
        }

        if (request.hasFilterFids()) {
            for (const FeatureId id : request.filterFids())
                mFids.insert(id.value());
        }

        if (request.hasSubsetOfAttributes()) {
            for (int index : request.subsetOfAttributes()) {
                if (index < 0 || index >= provider->fields().count()) {
                    mValid = false;
                    mError = QStringLiteral("属性子集索引越界: %1").arg(index);
                    return;
                }
                mSubset.insert(index);
            }
        }

        if (request.limit() == 0 || (request.hasFilterRect() && mRect.isNull()))
            mNoMatches = true;

#ifdef OSM_WB_HAVE_GEOS
        if (request.hasFilterRect() && !mRect.isNull()) {
            const QString wkt =
                QStringLiteral("POLYGON ((%1 %2, %3 %2, %3 %4, %1 %4, %1 %2))")
                    .arg(number(mRect.left()), number(mRect.top()),
                         number(mRect.right()), number(mRect.bottom()));
            mRectGeom = Geometry::fromWkt(wkt);
            if (mRectGeom.isNull()) {
                mValid = false;
                mError = QStringLiteral("无法构造过滤矩形几何");
            }
        }
#endif
    }

    bool next(Feature &feature) override
    {
        if (!mValid || mNoMatches || mFinished)
            return false;

        const QVector<Feature> &features = mProvider->mFeatures;
        while (mIndex < features.size()) {
            const Feature &candidate = features.at(mIndex++);

            if (mRequest.hasFilterFids() && !mFids.contains(candidate.id().value()))
                continue;

            if (mRequest.hasFilterRect()) {
                if (candidate.geometry().isNull())
                    continue;
#ifdef OSM_WB_HAVE_GEOS
                if (!candidate.geometry().intersects(mRectGeom))
                    continue;
#else
                if (!candidate.geometry().boundingBox().intersects(mRect))
                    continue;
#endif
            }

            feature = candidate;   // 值语义：几何深拷贝
            if (mRequest.noGeometry())
                feature.clearGeometry();

            if (mRequest.hasSubsetOfAttributes()) {
                QVector<QVariant> &attributes = feature.attributes();
                for (int i = 0; i < attributes.size(); ++i) {
                    if (!mSubset.contains(i))
                        attributes[i] = QVariant();
                }
            }

            ++mReturned;
            if (mRequest.limit() > 0 && mReturned >= mRequest.limit())
                mFinished = true;
            return true;
        }

        mFinished = true;
        return false;
    }

    void close() override { mValid = false; }
    bool isValid() const override { return mValid; }
    QString lastError() const override { return mError; }

private:
    const MemoryDataProvider *mProvider = nullptr;
    FeatureRequest mRequest;
    QRectF mRect;
    QSet<qint64> mFids;
    QSet<int> mSubset;
    int mIndex = 0;
    int mReturned = 0;
    bool mValid = true;
    bool mFinished = false;
    bool mNoMatches = false;
    QString mError;
#ifdef OSM_WB_HAVE_GEOS
    Geometry mRectGeom;
#endif
};

// ---- 生命周期 ----

MemoryDataProvider::MemoryDataProvider(const Fields &fields,
                                       const CoordinateReferenceSystem &crs,
                                       WkbType wkbType,
                                       QObject *parent)
    : DataProvider(parent)
    , mFields(fields)
    , mCrs(crs)
    , mWkbType(wkbType)
{
}

std::unique_ptr<DataProvider> MemoryDataProvider::fromUri(const DataSourceURI &uri,
                                                          QString *error)
{
    Fields fields;
    QString parseError;

    for (const QString &spec : uri.params(QStringLiteral("field"))) {
        const QStringList parts = spec.split(QLatin1Char(':'));
        if (parts.size() < 2 || parts.size() > 4) {
            parseError = QStringLiteral("field 参数格式应为 name:Type[:length[:precision]]：%1")
                             .arg(spec);
            break;
        }

        const QString fieldName = parts.at(0).trimmed();
        if (fieldName.isEmpty()) {
            parseError = QStringLiteral("field 参数缺少字段名：%1").arg(spec);
            break;
        }
        if (fields.indexOf(fieldName) >= 0) {
            parseError = QStringLiteral("字段名重复：%1").arg(fieldName);
            break;
        }

        bool ok = false;
        const FieldType type = fieldTypeFromName(parts.at(1), &ok);
        if (!ok) {
            parseError = QStringLiteral("未知字段类型：%1").arg(parts.at(1));
            break;
        }

        int length = 0;
        int precision = 0;
        if (parts.size() > 2) {
            length = parts.at(2).toInt(&ok);
            if (!ok || length < 0) {
                parseError = QStringLiteral("字段长度非法：%1").arg(parts.at(2));
                break;
            }
        }
        if (parts.size() > 3) {
            precision = parts.at(3).toInt(&ok);
            if (!ok || precision < 0) {
                parseError = QStringLiteral("字段精度非法：%1").arg(parts.at(3));
                break;
            }
        }

        fields.append(Field(fieldName, type, length, precision));
    }

    WkbType wkbType = WkbType::Unknown;
    if (parseError.isEmpty() && uri.hasParam(QStringLiteral("geometry"))) {
        bool ok = false;
        wkbType = wkbTypeFromName(uri.param(QStringLiteral("geometry")), &ok);
        if (!ok)
            parseError = QStringLiteral("未知几何类型：%1")
                             .arg(uri.param(QStringLiteral("geometry")));
    }

    CoordinateReferenceSystem crs;
    if (parseError.isEmpty() && uri.hasParam(QStringLiteral("crs"))) {
        crs = CoordinateReferenceSystem::fromAuthId(uri.param(QStringLiteral("crs")));
        if (!crs.isValid())
            parseError = QStringLiteral("非法 CRS：%1").arg(uri.param(QStringLiteral("crs")));
    }

    if (!parseError.isEmpty()) {
        if (error)
            *error = parseError;
        return nullptr;
    }

    return std::make_unique<MemoryDataProvider>(fields, crs, wkbType);
}

// ---- 元数据 ----

DataProviderCapabilities MemoryDataProvider::capabilities() const
{
    return DataProviderCapability::Read
         | DataProviderCapability::AddFeatures
         | DataProviderCapability::DeleteFeatures
         | DataProviderCapability::ChangeAttributeValues
         | DataProviderCapability::ChangeGeometries
         | DataProviderCapability::Transactions
         | DataProviderCapability::SpatialFilter;
}

qint64 MemoryDataProvider::featureCount()
{
    clearLastError();
    if (!ensureOpen())
        return -1;
    return mFeatures.size();
}

QRectF MemoryDataProvider::extent()
{
    clearLastError();
    if (!ensureOpen())
        return QRectF();
    if (!mExtentDirty)
        return mExtent;

    QRectF box;
    bool hasBox = false;
    for (const Feature &feature : mFeatures) {
        // 注意：点的 bbox 是 QRectF(x, y, 0, 0)，isNull() 为真但不能跳过
        if (feature.geometry().isEmpty())
            continue;
        const QRectF b = feature.geometry().boundingBox();
        if (!hasBox) {
            box = b;
            hasBox = true;
            continue;
        }
        box.setLeft(qMin(box.left(), b.left()));
        box.setTop(qMin(box.top(), b.top()));
        box.setRight(qMax(box.right(), b.right()));
        box.setBottom(qMax(box.bottom(), b.bottom()));
    }
    mExtent = box;
    mExtentDirty = false;
    return mExtent;
}

FeatureIterator MemoryDataProvider::getFeatures(const FeatureRequest &request)
{
    clearLastError();
    const QString openError = mOpen ? QString() : QStringLiteral("数据源已关闭");
    std::unique_ptr<FeatureIteratorBackend> backend =
        std::make_unique<MemoryFeatureIteratorBackend>(this, request, openError);
    return FeatureIterator(std::move(backend));
}

// ---- 写入 ----

bool MemoryDataProvider::normalizeFeatures(const QVector<Feature> &input,
                                            QVector<Feature> *output,
                                            QString *error) const
{
    output->clear();
    output->reserve(input.size());

    for (int fi = 0; fi < input.size(); ++fi) {
        Feature feature = input.at(fi);
        const QVector<QVariant> raw = feature.attributes();
        if (raw.size() > mFields.count()) {
            *error = QStringLiteral("第 %1 个要素的属性数 %2 超过字段数 %3")
                         .arg(fi).arg(raw.size()).arg(mFields.count());
            return false;
        }

        QVector<QVariant> values(mFields.count());
        for (int i = 0; i < raw.size(); ++i) {
            QString convertError;
            values[i] = mFields.convertValue(i, raw.at(i), &convertError);
            if (!convertError.isEmpty()) {
                *error = QStringLiteral("第 %1 个要素：%2").arg(fi).arg(convertError);
                return false;
            }
        }
        feature.setAttributes(values);
        output->append(std::move(feature));
    }
    return true;
}

bool MemoryDataProvider::addFeatures(QVector<Feature> &features)
{
    clearLastError();
    if (!ensureOpen())
        return false;
    if (features.isEmpty())
        return true;

    QVector<Feature> prepared;
    QString error;
    if (!normalizeFeatures(features, &prepared, &error)) {
        setLastError(error);
        return false;
    }

    QVector<qint64> assigned;
    assigned.reserve(prepared.size());
    for (Feature &feature : prepared) {
        const qint64 id = mNextFid++;
        feature.setId(FeatureId(id));
        assigned.append(id);
    }

    for (Feature &feature : prepared) {
        mIndex.insert(feature.id().value(), mFeatures.size());
        mFeatures.append(std::move(feature));
    }
    for (int i = 0; i < features.size(); ++i)
        features[i].setId(FeatureId(assigned.at(i)));

    invalidateExtent();
    emit dataChanged();
    return true;
}

bool MemoryDataProvider::deleteFeatures(const QList<FeatureId> &ids)
{
    clearLastError();
    if (!ensureOpen())
        return false;
    if (ids.isEmpty())
        return true;

    QSet<qint64> toDelete;
    for (const FeatureId id : ids) {
        if (!mIndex.contains(id.value())) {
            setLastError(QStringLiteral("要素 id 不存在: %1").arg(id.value()));
            return false;
        }
        toDelete.insert(id.value());
    }

    QVector<Feature> kept;
    kept.reserve(mFeatures.size() - toDelete.size());
    for (Feature &feature : mFeatures) {
        if (!toDelete.contains(feature.id().value()))
            kept.append(std::move(feature));
    }
    mFeatures = std::move(kept);
    rebuildIndex();
    invalidateExtent();
    emit dataChanged();
    return true;
}

bool MemoryDataProvider::changeAttributeValues(
    const QHash<FeatureId, QHash<int, QVariant>> &changes)
{
    clearLastError();
    if (!ensureOpen())
        return false;
    if (changes.isEmpty())
        return true;

    QHash<qint64, QHash<int, QVariant>> prepared;
    for (auto it = changes.constBegin(); it != changes.constEnd(); ++it) {
        if (!mIndex.contains(it.key().value())) {
            setLastError(QStringLiteral("要素 id 不存在: %1").arg(it.key().value()));
            return false;
        }

        QHash<int, QVariant> values;
        for (auto vit = it.value().constBegin(); vit != it.value().constEnd(); ++vit) {
            if (vit.key() < 0 || vit.key() >= mFields.count()) {
                setLastError(QStringLiteral("属性索引越界: %1").arg(vit.key()));
                return false;
            }
            QString convertError;
            const QVariant value = mFields.convertValue(vit.key(), vit.value(), &convertError);
            if (!convertError.isEmpty()) {
                setLastError(convertError);
                return false;
            }
            values.insert(vit.key(), value);
        }
        prepared.insert(it.key().value(), values);
    }

    for (auto it = prepared.constBegin(); it != prepared.constEnd(); ++it) {
        Feature &feature = mFeatures[mIndex.value(it.key())];
        for (auto vit = it.value().constBegin(); vit != it.value().constEnd(); ++vit)
            feature.setAttribute(vit.key(), vit.value());
    }

    invalidateExtent();
    emit dataChanged();
    return true;
}

bool MemoryDataProvider::changeGeometryValues(
    const QHash<FeatureId, Geometry> &geometries)
{
    clearLastError();
    if (!ensureOpen())
        return false;
    if (geometries.isEmpty())
        return true;

    for (auto it = geometries.constBegin(); it != geometries.constEnd(); ++it) {
        if (!mIndex.contains(it.key().value())) {
            setLastError(QStringLiteral("要素 id 不存在: %1").arg(it.key().value()));
            return false;
        }
    }
    for (auto it = geometries.constBegin(); it != geometries.constEnd(); ++it)
        mFeatures[mIndex.value(it.key().value())].setGeometry(it.value());

    invalidateExtent();
    emit dataChanged();
    return true;
}

// ---- 事务 ----

bool MemoryDataProvider::beginTransaction()
{
    clearLastError();
    if (!ensureOpen())
        return false;
    if (mInTransaction) {
        setLastError(QStringLiteral("事务嵌套不受支持"));
        return false;
    }
    mSnapshot = mFeatures;   // 值语义深拷贝（含几何）
    mInTransaction = true;
    return true;
}

bool MemoryDataProvider::commitTransaction()
{
    clearLastError();
    if (!ensureOpen())
        return false;
    if (!mInTransaction) {
        setLastError(QStringLiteral("当前没有进行中的事务"));
        return false;
    }
    mSnapshot.clear();
    mInTransaction = false;
    return true;
}

bool MemoryDataProvider::rollbackTransaction()
{
    clearLastError();
    if (!ensureOpen())
        return false;
    if (!mInTransaction) {
        setLastError(QStringLiteral("当前没有进行中的事务"));
        return false;
    }
    mFeatures = std::move(mSnapshot);
    mSnapshot.clear();
    mInTransaction = false;
    rebuildIndex();
    invalidateExtent();
    emit dataChanged();
    return true;
}

// ---- 生命周期 ----

void MemoryDataProvider::close()
{
    if (!mOpen)
        return;
    mFeatures.clear();
    mIndex.clear();
    mSnapshot.clear();
    mInTransaction = false;
    mOpen = false;
    invalidateExtent();
}

void MemoryDataProvider::rebuildIndex()
{
    mIndex.clear();
    mIndex.reserve(mFeatures.size());
    for (int i = 0; i < mFeatures.size(); ++i)
        mIndex.insert(mFeatures.at(i).id().value(), i);
}

} // namespace core
