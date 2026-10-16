// ============================================================================
// core/feature/Feature.cpp —— Feature 实现
// 说明见 Feature.h；非平凡逻辑只有越界语义与全量比较。
// ============================================================================

#include "data/feature/Feature.h"

#include "data/feature/Fields.h"

namespace core {

QVariant Feature::attribute(int index) const
{
    if (index < 0 || index >= mAttributes.size())
        return QVariant();   // NULL（与 Fields 的 NULL 约定一致）
    return mAttributes.at(index);
}

QVariant Feature::attribute(const QString &name, const Fields &fields) const
{
    const int index = fields.indexOf(name);
    if (index < 0)
        return QVariant();
    return attribute(index);
}

void Feature::setAttribute(int index, const QVariant &value)
{
    if (index >= mAttributes.size())
        mAttributes.resize(index + 1);   // 新位置默认无效 QVariant（NULL）
    mAttributes[index] = value;
}

bool Feature::operator==(const Feature &other) const
{
    if (mId != other.mId || mAttributes != other.mAttributes)
        return false;
    // 几何按拓扑相等比较；未装 GEOS 时 Geometry 是桩实现（恒为 null），
    // 此处退化为 null==null → true，语义无损。
    return mGeometry == other.mGeometry;
}

} // namespace core
