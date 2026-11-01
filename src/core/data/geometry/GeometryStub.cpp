// ============================================================================
// core/geometry/GeometryStub.cpp —— Geometry 的桩实现（未找到 GEOS 时编译）
//
// 本文件只在未找到 GEOS 时参与编译（见 src/core/CMakeLists.txt，与
// geometry.cpp 二选一）。桩语义：几何恒为 null——工厂返回 null、序列化
// 返回空、谓词返回 false、度量返回 NaN、构造运算返回 null。装好 GEOS 后
// 重新配置，构建自动切换到 geometry.cpp 真实实现。
//
// 注意：本文件与 geometry.cpp 必须保持接口一一对应；transformed() 的定义
// 随 CoordinateTransform（设计顺序 5）一并落地，两份实现都暂不提供。
// ============================================================================

#include "data/geometry/Geometry.h"

#include <cmath>
#include <limits>

namespace core {

// ---- 生命周期：恒为 null，默认浅语义即正确 ----

Geometry::Geometry() noexcept = default;

Geometry::Geometry(GEOSGeom_t *g) noexcept
    : mGeom(g)
{
    // 无 GEOS 时外部无法构造 GEOSGeom_t，正常流程恒为 null
}

Geometry::~Geometry() = default;   // 无法销毁 GEOS 几何；恒为 null 时无资源可释放

Geometry::Geometry(const Geometry &) = default;          // 恒为 null，浅拷贝即深拷贝
Geometry::Geometry(Geometry &&) noexcept = default;
Geometry &Geometry::operator=(const Geometry &) = default;
Geometry &Geometry::operator=(Geometry &&) noexcept = default;

// ---- 工厂 ----

Geometry Geometry::fromWkt(const QString &, QString *error)
{
    if (error)
        *error = QStringLiteral("GEOS 未启用，无法解析几何");
    return Geometry();
}

Geometry Geometry::fromWkb(const QByteArray &, QString *error)
{
    if (error)
        *error = QStringLiteral("GEOS 未启用，无法解析几何");
    return Geometry();
}

Geometry Geometry::fromGeoJson(const QString &, QString *error)
{
    if (error)
        *error = QStringLiteral("GEOS 未启用，无法解析几何");
    return Geometry();
}

// ---- 序列化 ----

QString Geometry::asWkt() const { return QString(); }
QByteArray Geometry::asWkb() const { return QByteArray(); }
QString Geometry::asGeoJson() const { return QString(); }

// ---- 状态 ----

bool Geometry::isEmpty() const { return true; }   // null 视为 empty（与真实实现一致）
bool Geometry::isValid() const { return false; }
WkbType Geometry::wkbType() const { return WkbType::Unknown; }
QRectF Geometry::boundingBox() const { return QRectF(); }

// ---- 拓扑谓词 ----

bool Geometry::intersects(const Geometry &) const { return false; }
bool Geometry::contains(const Geometry &) const { return false; }
bool Geometry::disjoint(const Geometry &) const { return false; }
bool Geometry::equals(const Geometry &) const { return false; }

double Geometry::distance(const Geometry &) const
{
    return std::numeric_limits<double>::quiet_NaN();
}

bool Geometry::operator==(const Geometry &other) const
{
    return mGeom == other.mGeom;   // 恒为 null：null == null → true
}

// ---- 构造运算 ----

Geometry Geometry::intersection(const Geometry &) const { return Geometry(); }
Geometry Geometry::buffer(double, int) const { return Geometry(); }
Geometry Geometry::centroid() const { return Geometry(); }

double Geometry::area() const { return std::numeric_limits<double>::quiet_NaN(); }
double Geometry::length() const { return std::numeric_limits<double>::quiet_NaN(); }

} // namespace core
