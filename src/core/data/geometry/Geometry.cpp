// ============================================================================
// core/geometry/Geometry.cpp —— Geometry 实现
//
// GEOS C API 约定：所有调用都带每线程上下文句柄 ctx()（GEOS_init_r 创建、
// 线程退出时 RAII 销毁），因此本类实例天然绑定线程（见 Geometry.h 线程安全
// 说明）。错误路径一律返回 null 几何 / NaN / false，不抛异常。
// ============================================================================

#include "data/geometry/Geometry.h"

#include <geos_c.h>

#include <cmath>
#include <limits>
#include <vector>

namespace core {

namespace {

// 每线程一个 GEOS 上下文：GEOS 要求所有操作携带上下文，且错误状态存于其上；
// thread_local + 析构函数保证线程退出时自动 GEOS_finish_r。
struct ThreadContext
{
    ThreadContext() : handle(GEOS_init_r()) {}
    ~ThreadContext() { if (handle) GEOS_finish_r(handle); }
    ThreadContext(const ThreadContext &) = delete;
    ThreadContext &operator=(const ThreadContext &) = delete;
    GEOSContextHandle_t handle = nullptr;
};

GEOSContextHandle_t ctx()
{
    static thread_local ThreadContext t;
    return t.handle;
}

// GEOS 版本 >= 3.10 才提供 GeoJSON C API（reader/writer）。
// 注意只用 MAJOR/MINOR 判断：dev 版构建的 GEOS_VERSION_PATCH 是 "0dev"
// 这类非整数 token，参与算术会编译失败。
constexpr bool kHasGeoJsonApi =
#if GEOS_VERSION_MAJOR * 10000 + GEOS_VERSION_MINOR * 100 >= 31000
    true;
#else
    false;
#endif

} // namespace

// ---- 生命周期（五法则） ----

Geometry::Geometry() noexcept = default;

Geometry::Geometry(GEOSGeom_t *g) noexcept
    : mGeom(g)
{
}

Geometry::~Geometry()
{
    if (mGeom)
        GEOSGeom_destroy_r(ctx(), mGeom);
}

Geometry::Geometry(const Geometry &other)
    : mGeom(other.mGeom ? GEOSGeom_clone_r(ctx(), other.mGeom) : nullptr)
{
}

Geometry::Geometry(Geometry &&other) noexcept
    : mGeom(other.mGeom)
{
    other.mGeom = nullptr;
}

Geometry &Geometry::operator=(const Geometry &other)
{
    if (this == &other)
        return *this;
    // 先克隆再销毁：克隆失败（罕见）时保持原状态不变
    GEOSGeom_t *clone = other.mGeom ? GEOSGeom_clone_r(ctx(), other.mGeom) : nullptr;
    if (mGeom)
        GEOSGeom_destroy_r(ctx(), mGeom);
    mGeom = clone;
    return *this;
}

Geometry &Geometry::operator=(Geometry &&other) noexcept
{
    if (this == &other)
        return *this;
    if (mGeom)
        GEOSGeom_destroy_r(ctx(), mGeom);
    mGeom = other.mGeom;
    other.mGeom = nullptr;
    return *this;
}

// ---- 工厂 ----

Geometry Geometry::fromWkt(const QString &wkt, QString *error)
{
    const QByteArray utf8 = wkt.toUtf8();
    GEOSGeom_t *g = GEOSGeomFromWKT_r(ctx(), utf8.constData());
    if (!g) {
        if (error)
            *error = QStringLiteral("WKT 解析失败");
        return Geometry();
    }
    return Geometry(g);
}

Geometry Geometry::fromWkb(const QByteArray &wkb, QString *error)
{
    if (wkb.isEmpty())
        return Geometry();
    // 注意：只接受 ISO WKB；PostGIS 的 EWKB（SRID 标志位）需 Provider 剥掉
    // 标志与 SRID 后再传入。
    GEOSGeom_t *g = GEOSGeomFromWKB_buf_r(
        ctx(), reinterpret_cast<const unsigned char *>(wkb.constData()),
        static_cast<size_t>(wkb.size()));
    if (!g) {
        if (error)
            *error = QStringLiteral("WKB 解析失败");
        return Geometry();
    }
    return Geometry(g);
}

Geometry Geometry::fromGeoJson(const QString &json, QString *error)
{
    if (!kHasGeoJsonApi) {
        if (error)
            *error = QStringLiteral("GeoJSON 需要 GEOS >= 3.10");
        return Geometry();
    }
#if GEOS_VERSION_MAJOR * 10000 + GEOS_VERSION_MINOR * 100 >= 31000
    GEOSGeoJSONReader *reader = GEOSGeoJSONReader_create_r(ctx());
    if (!reader)
        return Geometry();
    const QByteArray utf8 = json.toUtf8();
    GEOSGeom_t *g = GEOSGeoJSONReader_readGeometry_r(ctx(), reader, utf8.constData());
    GEOSGeoJSONReader_destroy_r(ctx(), reader);
    if (!g) {
        if (error)
            *error = QStringLiteral("GeoJSON 解析失败");
        return Geometry();
    }
    return Geometry(g);
#endif
}

// ---- 序列化 ----

QString Geometry::asWkt() const
{
    if (!mGeom)
        return QString();
    GEOSWKTWriter *writer = GEOSWKTWriter_create_r(ctx());
    char *wkt = GEOSWKTWriter_write_r(ctx(), writer, mGeom);
    const QString out = QString::fromUtf8(wkt);
    GEOSFree_r(ctx(), wkt);
    GEOSWKTWriter_destroy_r(ctx(), writer);
    return out;
}

QByteArray Geometry::asWkb() const
{
    if (!mGeom)
        return QByteArray();
    size_t size = 0;
    unsigned char *buf = GEOSGeomToWKB_buf_r(ctx(), mGeom, &size);
    if (!buf)
        return QByteArray();
    const QByteArray out(reinterpret_cast<const char *>(buf), static_cast<int>(size));
    GEOSFree_r(ctx(), buf);
    return out;
}

QString Geometry::asGeoJson() const
{
    if (!mGeom)
        return QString();
    if (!kHasGeoJsonApi)
        return QString();
#if GEOS_VERSION_MAJOR * 10000 + GEOS_VERSION_MINOR * 100 >= 31000
    GEOSGeoJSONWriter *writer = GEOSGeoJSONWriter_create_r(ctx());
    char *json = GEOSGeoJSONWriter_writeGeometry_r(ctx(), writer, mGeom, -1);
    const QString out = QString::fromUtf8(json);
    GEOSFree_r(ctx(), json);
    GEOSGeoJSONWriter_destroy_r(ctx(), writer);
    return out;
#endif
}

// ---- 状态 ----

bool Geometry::isEmpty() const
{
    if (!mGeom)
        return true;   // null 视为 empty（与 QGIS 一致）
    return GEOSisEmpty_r(ctx(), mGeom) == 1;
}

WkbType Geometry::wkbType() const
{
    if (!mGeom)
        return WkbType::Unknown;
    switch (GEOSGeomTypeId_r(ctx(), mGeom)) {
    case GEOS_POINT:               return WkbType::Point;
    case GEOS_LINESTRING:          return WkbType::LineString;
    case GEOS_LINEARRING:          return WkbType::LineString;   // 环按线串归类
    case GEOS_POLYGON:             return WkbType::Polygon;
    case GEOS_MULTIPOINT:          return WkbType::MultiPoint;
    case GEOS_MULTILINESTRING:     return WkbType::MultiLineString;
    case GEOS_MULTIPOLYGON:        return WkbType::MultiPolygon;
    case GEOS_GEOMETRYCOLLECTION:  return WkbType::GeometryCollection;
    default:                       return WkbType::Unknown;
    }
}

QRectF Geometry::boundingBox() const
{
    if (!mGeom)
        return QRectF();
    double xmin = 0.0, ymin = 0.0, xmax = 0.0, ymax = 0.0;
    if (!GEOSGeom_getXMin_r(ctx(), mGeom, &xmin)
        || !GEOSGeom_getYMin_r(ctx(), mGeom, &ymin)
        || !GEOSGeom_getXMax_r(ctx(), mGeom, &xmax)
        || !GEOSGeom_getYMax_r(ctx(), mGeom, &ymax))
        return QRectF();
    return QRectF(QPointF(xmin, ymin), QPointF(xmax, ymax));
}

// ---- 拓扑谓词 ----

bool Geometry::isValid() const
{
    return mGeom && GEOSisValid_r(ctx(), mGeom) == 1;
}

bool Geometry::intersects(const Geometry &other) const
{
    if (!mGeom || !other.mGeom)
        return false;
    return GEOSIntersects_r(ctx(), mGeom, other.mGeom) == 1;
}

bool Geometry::contains(const Geometry &other) const
{
    if (!mGeom || !other.mGeom)
        return false;
    return GEOSContains_r(ctx(), mGeom, other.mGeom) == 1;
}

bool Geometry::disjoint(const Geometry &other) const
{
    if (!mGeom || !other.mGeom)
        return false;
    return GEOSDisjoint_r(ctx(), mGeom, other.mGeom) == 1;
}

bool Geometry::equals(const Geometry &other) const
{
    if (!mGeom || !other.mGeom)
        return false;
    return GEOSEquals_r(ctx(), mGeom, other.mGeom) == 1;
}

bool Geometry::operator==(const Geometry &other) const
{
    if (!mGeom || !other.mGeom)
        return mGeom == other.mGeom;   // 同为 null → true；一 null 一非 null → false
    return GEOSEquals_r(ctx(), mGeom, other.mGeom) == 1;
}

double Geometry::distance(const Geometry &other) const
{
    if (!mGeom || !other.mGeom)
        return std::numeric_limits<double>::quiet_NaN();
    double dist = 0.0;
    if (!GEOSDistance_r(ctx(), mGeom, other.mGeom, &dist))
        return std::numeric_limits<double>::quiet_NaN();
    return dist;
}

// ---- 构造运算 ----

Geometry Geometry::intersection(const Geometry &other) const
{
    if (!mGeom || !other.mGeom)
        return Geometry();
    return Geometry(GEOSIntersection_r(ctx(), mGeom, other.mGeom));
}

Geometry Geometry::buffer(double width, int quadSegs) const
{
    if (!mGeom)
        return Geometry();
    return Geometry(GEOSBuffer_r(ctx(), mGeom, width, quadSegs));
}

Geometry Geometry::centroid() const
{
    if (!mGeom)
        return Geometry();
    return Geometry(GEOSGetCentroid_r(ctx(), mGeom));
}

double Geometry::area() const
{
    if (!mGeom)
        return std::numeric_limits<double>::quiet_NaN();
    double a = 0.0;
    if (!GEOSArea_r(ctx(), mGeom, &a))
        return std::numeric_limits<double>::quiet_NaN();
    return a;
}

double Geometry::length() const
{
    if (!mGeom)
        return std::numeric_limits<double>::quiet_NaN();
    double l = 0.0;
    if (!GEOSLength_r(ctx(), mGeom, &l))
        return std::numeric_limits<double>::quiet_NaN();
    return l;
}

// transformed(const CoordinateTransform &) 的定义随 CoordinateTransform
// （设计顺序 5）一并落地：坐标级递归重建需要其完整定义，头文件先声明接口。

} // namespace core
