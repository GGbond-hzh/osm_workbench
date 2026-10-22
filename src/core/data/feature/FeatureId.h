// ============================================================================
// core/feature/FeatureId.h —— 要素唯一标识
//
// 职责：全库流通的要素 key。Feature 的属性/几何查询、EditBuffer 的增删改
//       记录、Provider 的读取接口都以它为索引。
// 取值约定：
//     >= 0     Provider 分配的正式 id（PostGIS 序列可能从 0 或 1 起，勿假设）
//     kNullId  无效/缺失标识（-1）
//     < kNullId 编辑缓冲为未提交新要素分配的临时 id（从 -2 起递减分配），
//              commit 后由 Provider 重分配正式 id；分配规则见 EditBuffer。
// 与 QGIS 的差异：QGIS 用裸 typedef qint64 QgsFeatureId + FID_IS_NEW(fid<0) 宏；
//     本项目用强类型（防与索引/计数混用），且 isNew() 排除 kNullId——
//     QGIS 的 FID_IS_NEW(-1) 为 true，把"无标识"判成"新要素"是历史遗留的
//     语义瑕疵，这里显式修正。
// 线程安全：不可变值类型，天然线程安全，可跨线程任意拷贝。
// ============================================================================

#pragma once

#include <QtCore/qglobal.h>
#include <QtCore/qhashfunctions.h>
#include <QtCore/qmetatype.h>
#include <QtCore/qtypeinfo.h>

namespace core {

class FeatureId
{
public:
    /** 无效标识的取值（-1）。合法 fid 从不取负值哨兵。 */
    static constexpr qint64 kNullId = -1;

    /** 构造无效标识。 */
    constexpr FeatureId() noexcept = default;

    /** 由 64 位整数显式构造（不提供隐式转换，防止与索引/计数混用）。 */
    constexpr explicit FeatureId(qint64 value) noexcept : mValue(value) {}

    /** 底层整数值。 */
    constexpr qint64 value() const noexcept { return mValue; }

    /** 是否为无效标识（kNullId）。 */
    constexpr bool isNull() const noexcept { return mValue == kNullId; }

    /** 是否为编辑缓冲分配的临时新要素 id（< kNullId，即 <= -2）。 */
    constexpr bool isNew() const noexcept { return mValue < kNullId; }

    friend constexpr bool operator==(FeatureId a, FeatureId b) noexcept { return a.mValue == b.mValue; }
    friend constexpr bool operator!=(FeatureId a, FeatureId b) noexcept { return a.mValue != b.mValue; }
    friend constexpr bool operator<(FeatureId a, FeatureId b) noexcept { return a.mValue < b.mValue; }
    friend constexpr bool operator<=(FeatureId a, FeatureId b) noexcept { return a.mValue <= b.mValue; }
    friend constexpr bool operator>(FeatureId a, FeatureId b) noexcept { return a.mValue > b.mValue; }
    friend constexpr bool operator>=(FeatureId a, FeatureId b) noexcept { return a.mValue >= b.mValue; }

private:
    qint64 mValue = kNullId;
};

/** qHash 支持：作为 QHash<FeatureId, ...> / QSet<FeatureId> 的键。 */
inline size_t qHash(FeatureId id, size_t seed = 0) noexcept
{
    return ::qHash(id.value(), seed);   // 必须限定全局：未限定会解析到本函数自身
}

} // namespace core

Q_DECLARE_TYPEINFO(core::FeatureId, Q_PRIMITIVE_TYPE);   // 容器按值紧凑存储
Q_DECLARE_METATYPE(core::FeatureId)                      // 可进 QVariant / 信号槽队列
