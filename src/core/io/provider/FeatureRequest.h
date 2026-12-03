// ============================================================================
// core/io/provider/FeatureRequest.h —— 要素查询请求
//
// 职责：描述一次 getFeatures 的过滤条件，不绑定任何数据源方言。
// 语义：
//   - 多个条件之间是 AND；
//   - filterRect 使用 Provider 的 CRS，按“精确相交”判定（不是仅 bbox 粗筛）；
//   - limit = -1 不限，0 表示立即结束；
//   - subsetOfAttributes 未选中的属性读出为无效 QVariant（NULL），fid 始终有值；
//   - noGeometry 时输出的 Feature 不携带几何。
// 值语义：调参器，可自由拷贝。
// ============================================================================

#pragma once
#include <optional>

#include "data/feature/FeatureId.h"

#include <QtCore/qlist.h>
#include <QtCore/qrect.h>
#include <QtCore/qvector.h>

namespace core {

class FeatureRequest
{
public:
    FeatureRequest() = default;

    FeatureRequest &setFilterRect(const QRectF &rect)
    {
        mFilterRect = rect;
        mHasFilterRect = true;
        return *this;
    }
    bool hasFilterRect() const { return mHasFilterRect; }
    QRectF filterRect() const { return mFilterRect; }

    FeatureRequest &setFilterFids(const QList<FeatureId> &fids)
    {
        mFilterFids = fids;
        mHasFilterFids = true;
        return *this;
    }
    bool hasFilterFids() const { return mHasFilterFids; }
    QList<FeatureId> filterFids() const { return mFilterFids; }

    FeatureRequest &setLimit(int limit)
    {
        mLimit = limit;
        return *this;
    }
    FeatureRequest &setPage(std::optional<qint64> after, int size)
    {
        mPaged = true;
        mAfter = after;
        return setLimit(size);
    }
    bool paged() const { return mPaged; }
    std::optional<qint64> after() const { return mAfter; }
    int limit() const { return mLimit; }

    FeatureRequest &setNoGeometry(bool noGeometry)
    {
        mNoGeometry = noGeometry;
        return *this;
    }
    bool noGeometry() const { return mNoGeometry; }

    FeatureRequest &setSubsetOfAttributes(const QVector<int> &indices)
    {
        mSubset = indices;
        mHasSubset = true;
        return *this;
    }
    bool hasSubsetOfAttributes() const { return mHasSubset; }
    QVector<int> subsetOfAttributes() const { return mSubset; }

private:
    QRectF mFilterRect;
    bool mHasFilterRect = false;
    QList<FeatureId> mFilterFids;
    bool mHasFilterFids = false;
    bool mPaged = false;
    std::optional<qint64> mAfter;
    int mLimit = -1;
    bool mNoGeometry = false;
    QVector<int> mSubset;
    bool mHasSubset = false;
};

} // namespace core
