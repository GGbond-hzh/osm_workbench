// ============================================================================
// core/geometry/Geometry.h —— GEOS 几何的 RAII 值语义包装
//
// 职责：持有 GEOSGeom_t* 并管理生命周期；序列化（WKT/WKB/GeoJSON）、拓扑
//       谓词与构造运算、投影转换入口。不携带 CRS（由 VectorLayer 统一管理）。
// 设计决策：GEOS 为唯一真源，不缓存 WKB（见 docs 设计会话决策 1）；
//       null 与 empty 是两个概念——isNull() = 不持有几何（SQL NULL），
//       isEmpty() = 持有但为空（如 POINT EMPTY），Provider 导入必须分清。
// 线程安全：GEOS 几何连并发读同一实例都不安全。约定实例的构造、使用、析构
//       必须在同一线程；跨线程传递请 asWkb() 序列化后重建（worker 解析 →
//       GUI 展示的边界由 VectorLayer 负责序列化）。
// 头文件不包含 geos_c.h：GEOSGeom_t 只前置声明，使用者无需安装 GEOS 头文件。
// ============================================================================

#pragma once

#include "WkbType.h"

#include <QtCore/qbytearray.h>
#include <QtCore/qmetatype.h>
#include <QtCore/qrect.h>
#include <QtCore/qstring.h>

struct GEOSGeom_t;   // GEOS C API 的不透明几何类型（完整定义在 geos_c.h）

namespace core {

class CoordinateTransform;   // 前置声明，.cpp 才包含（避免模块内环）

class Geometry
{
public:
    Geometry() noexcept;                 ///< null 几何
    /** 接管 GEOS 几何所有权（Provider/内部使用；调用后 @a g 归本对象）。 */
    explicit Geometry(GEOSGeom_t *g) noexcept;
    ~Geometry();
    Geometry(const Geometry &other);     ///< 深拷贝（GEOSGeom_clone）
    Geometry(Geometry &&other) noexcept;
    Geometry &operator=(const Geometry &other);
    Geometry &operator=(Geometry &&other) noexcept;

    /** 工厂：失败返回 null 几何，@a error 非空时写入原因。 */
    static Geometry fromWkt(const QString &wkt, QString *error = nullptr);
    static Geometry fromWkb(const QByteArray &wkb, QString *error = nullptr);
    /** 需要 GEOS >= 3.10；低版本返回 null 并在 @a error 说明。 */
    static Geometry fromGeoJson(const QString &json, QString *error = nullptr);

    QString asWkt() const;               ///< null 时返回空串
    QByteArray asWkb() const;            ///< ISO WKB，不含 SRID（EWKB 是 Provider 的职责）
    QString asGeoJson() const;   ///< 需要 GEOS >= 3.10；小数精度由 GEOS 默认控制（C API 未暴露精度设置）

    bool isNull() const noexcept { return mGeom == nullptr; }
    bool isEmpty() const;                ///< null 或空几何（与 QGIS 语义一致）
    bool isValid() const;                ///< GEOS validity; null/stub returns false
    WkbType wkbType() const;             ///< null 时 Unknown
    QRectF boundingBox() const;          ///< null/empty 时返回空矩形

    // ---- 拓扑谓词（任一操作数为 null 返回 false） ----
    bool intersects(const Geometry &other) const;
    bool contains(const Geometry &other) const;
    bool disjoint(const Geometry &other) const;
    bool equals(const Geometry &other) const;       ///< 拓扑相等
    double distance(const Geometry &other) const;   ///< 失败返回 NaN
    /** 值语义相等：同为 null → true；否则按拓扑相等（GEOSEquals）。
     *  与 equals() 的差异：equals() 是几何谓词，任一操作数为 null 即 false。
     *  定义随 GEOS 模块一同编译（未启用时仅 Feature::operator== 在宏内引用）。 */
    bool operator==(const Geometry &other) const;
    bool operator!=(const Geometry &other) const { return !(*this == other); }

    // ---- 构造运算（失败/异常输入返回 null 几何） ----
    Geometry intersection(const Geometry &other) const;
    Geometry buffer(double width, int quadSegs = 8) const;
    Geometry centroid() const;                      ///< 点几何；empty 输入 → empty 点
    double area() const;                            ///< 失败返回 NaN
    double length() const;

    /** 投影转换（坐标级递归重建）。定义随 CoordinateTransform（设计顺序 5）
     *  一并落地；源/目标 CRS 相同时深拷贝直通。 */
    Geometry transformed(const CoordinateTransform &ct) const;

    /** 原始指针（仅供 Provider 批量导出等高级用途；不转移所有权）。 */
    const GEOSGeom_t *raw() const noexcept { return mGeom; }

private:
    GEOSGeom_t *mGeom = nullptr;         // 非 null 即拥有
};

} // namespace core

Q_DECLARE_METATYPE(core::Geometry)
