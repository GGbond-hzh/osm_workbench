// ============================================================================
// core/geometry/CrsCatalog.h —— 可转换坐标参考系统目录（不依赖 PROJ）
//
// 职责：列出程序内建的坐标系，并提供「WGS84 经纬度 ↔ 目标 CRS」的正反算。
//       覆盖范围：WGS84 / CGCS2000 / GCJ02 / BD09 地理坐标，Web 墨卡托
//       （EPSG:3857）、World Mercator（EPSG:3395）、WGS84 UTM 1–60 带（南北
//       半球）与 CGCS2000 3° 高斯-克吕格（CM 75E–135E，EPSG:4534–4554）。
// 思路：与 CoordinateTransform 一样刻意不引入 PROJ——公式写死、无全局状态。
//       基准面转换复用 CoordinateTransform；投影用椭球横轴墨卡托/墨卡托级数，
//       在中国及中纬度地区与 PROJ 的差异在毫米级（验证见报告）。
// 口径：OSM 图层的 lat/lon 恒为 WGS84，因此 toCrs() 的输入是 WGS84；
//       CGCS2000 与 WGS84 的差异在 0.1 mm 量级，按同一框架处理。
// 线程安全：纯函数，目录只读，天然线程安全。
// ============================================================================

#pragma once

#include "CoordinateTransform.h"

#include <QString>
#include <QVector>

namespace core {

enum class CrsKind {
    Geographic,   ///< 经纬度（度）
    Projected,    ///< 平面坐标（米）
};

enum class ProjectionMethod {
    None,
    WebMercator,          ///< 球体墨卡托（EPSG:3857）
    Mercator,             ///< 椭球墨卡托（EPSG:3395）
    TransverseMercator,   ///< 椭球横轴墨卡托（UTM / 高斯-克吕格）
};

/** 一个可转换的坐标参考系统。 */
struct CrsSpec
{
    QString authId;                 ///< "EPSG:4326" / "GCJ02" / "EPSG:32650"…
    QString name;                   ///< 中文显示名
    CrsKind kind = CrsKind::Geographic;
    GeoDatum datum = GeoDatum::Wgs84;
    ProjectionMethod method = ProjectionMethod::None;
    double centralMeridian = 0.0;   ///< 度
    double latitudeOfOrigin = 0.0;  ///< 度
    double scaleFactor = 1.0;
    double falseEasting = 0.0;      ///< 米
    double falseNorthing = 0.0;     ///< 米

    bool isProjected() const { return kind == CrsKind::Projected; }
};

/** 目标 CRS 下的一个点：地理坐标 x=经度、y=纬度；投影坐标 x=E、y=N。 */
struct CrsPoint {
    double x = 0.0;
    double y = 0.0;
};

/** 全部内建坐标系（顺序即界面顺序：地理在前、投影在后）。 */
const QVector<CrsSpec> &crsCatalog();

/** 按 authId 查找；找不到返回 nullptr。 */
const CrsSpec *findCrs(const QString &authId);

/** 显示名；找不到时原样返回 authId。 */
QString crsDisplayName(const QString &authId);

/**
 * WGS84 经纬度 → 目标 CRS。
 * clamped 只在 Web 墨卡托纬度截断时有意义（与 toWebMercator 一致）。
 */
bool toCrs(const CrsSpec &crs, const LonLat &wgs84, CrsPoint *out, bool *clamped = nullptr);

/** 目标 CRS → WGS84 经纬度。 */
bool fromCrs(const CrsSpec &crs, const CrsPoint &point, LonLat *out);

} // namespace core
