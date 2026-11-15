// ============================================================================
// core/geometry/CoordinateReferenceSystem.h —— 坐标参考系（CRS）
//
// 职责：以 authId（"AUTH:CODE"，如 "EPSG:4326"）表示 CRS，供 VectorLayer
//       统一管理、解释几何坐标。本类刻意不依赖 PROJ：纯存储/解析/比较，
//       保持值语义廉价——QGIS 的 QgsCoordinateReferenceSystem 的 authId 级
//       操作同样不触 PROJ。WKT 导入导出、isGeographic 等需要 PROJ 的能力
//       仍未实现；CoordinateTransform（设计顺序 6）v1 只承接基准面与
//       Web 墨卡托转换，同样不依赖 PROJ。
// 解析规则：按第一个 ':' 切分，auth 部分不区分大小写（规范化为大写），
//       code 部分保留原样（含 ':' 也允许，供特殊 auth 使用）。
// 线程安全：不可变值类型，天然线程安全。
// ============================================================================

#pragma once

#include <QtCore/qhashfunctions.h>
#include <QtCore/qmetatype.h>
#include <QtCore/qstring.h>
#include <QtCore/qtypeinfo.h>

#include <utility>

namespace core {

class CoordinateReferenceSystem
{
public:
    CoordinateReferenceSystem() = default;   ///< 无效 CRS

    /** 从 authId 解析（"EPSG:4326"）；格式不合法返回无效 CRS。 */
    static CoordinateReferenceSystem fromAuthId(const QString &authId);
    /** 从 EPSG 数值码构造（等价于 fromAuthId("EPSG:<code>")）。 */
    static CoordinateReferenceSystem fromEpsgCode(long code);

    bool isValid() const { return !mAuthId.isEmpty(); }

    /** 规范 authId（"EPSG:4326"）；无效 CRS 返回空串。 */
    QString authId() const { return mAuthId; }
    /** auth 部分（"EPSG"）；无效 CRS 返回空串。 */
    QString auth() const;
    /** code 部分（"4326"）；无效 CRS 返回空串。 */
    QString code() const;
    /** auth 为 EPSG 且 code 是纯数字时返回数值；否则返回 0。 */
    long epsgCode() const;

    friend bool operator==(const CoordinateReferenceSystem &a,
                           const CoordinateReferenceSystem &b)
    {
        return a.mAuthId == b.mAuthId;
    }
    friend bool operator!=(const CoordinateReferenceSystem &a,
                           const CoordinateReferenceSystem &b)
    {
        return !(a == b);
    }

private:
    explicit CoordinateReferenceSystem(QString authId)
        : mAuthId(std::move(authId))
    {
    }

    QString mAuthId;   // 规范形式：auth 大写 + ":" + code
};

inline size_t qHash(const CoordinateReferenceSystem &crs, size_t seed = 0) noexcept
{
    return ::qHash(crs.authId(), seed);   // 必须限定全局（同 FeatureId 的坑）
}

} // namespace core

Q_DECLARE_TYPEINFO(core::CoordinateReferenceSystem, Q_RELOCATABLE_TYPE);
Q_DECLARE_METATYPE(core::CoordinateReferenceSystem)
