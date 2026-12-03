// ============================================================================
// core/geometry/CoordinateTransform.h —— 坐标转换（基准面 + Web 墨卡托投影）
//
// 职责：在 WGS84 / GCJ02（火星坐标）/ BD09（百度坐标）之间互转，以及经纬度
//       与 Web 墨卡托（EPSG:3857）平面坐标的正反算。对应 QGIS 的坐标转换
//       模块（QgsCoordinateTransform）里最常用的两项能力。
// 思路：v1 刻意不依赖 PROJ——只实现作业要求的固定转换，公式写死、无外部
//       状态、无全局缓存，便于单元测试与跨平台构建。远期接入 PROJ 时由本类
//       承接 WKT / isGeographic 等能力，这里的两组 API 保持不变。
// 口径：GCJ02 用公开解析式（Krasovsky 1940 椭球）；境外按矩形近似原值返回；
//       GCJ02 → WGS84 无闭式逆解，用不动点迭代，且只接受能正算还原的反解
//       候选（矩形边界带约 0.004° 不可逆）；BD09 为极坐标变换；
//       EPSG:3857 用球体 R = 6378137 m，纬度截断到 ±85.05112878°。
// 线程安全：纯静态函数、无全局状态，天然线程安全。
// ============================================================================

#pragma once

#include <QString>

namespace core {

/** 本模块覆盖的三种地理基准面。 */
enum class GeoDatum {
    Wgs84,   ///< WGS84 经纬度（GPS / OSM 原始坐标）
    Gcj02,   ///< 火星坐标（国测局加密坐标，中国大陆在线地图通用）
    Bd09,    ///< 百度坐标（在 GCJ02 基础上再做一次极坐标偏移）
    Cgcs2000, ///< 国家大地坐标系 2000（与 WGS84 差异在 0.1 mm 量级，按同一框架处理）
};

/** 经纬度（度，东经/北纬为正）。 */
struct LonLat {
    double lon = 0.0;
    double lat = 0.0;
};

/** Web 墨卡托平面坐标（米，EPSG:3857）。 */
struct WebMercatorPoint {
    double x = 0.0;
    double y = 0.0;
};

class CoordinateTransform
{
public:
    /** EPSG:3857 的球体半径（米）。 */
    static constexpr double WebMercatorRadius = 6378137.0;
    /**
     * Web 墨卡托可表示的纬度上限（度）。
     * 该值使投影后的 |y| 约为 20037508.343 m（即半个赤道周长）；超出部分
     * 没有有限投影值。它与精确极限 85.0511287798066° 的差在 0.25 mm 量级，
     * 属于业界通用取值。
     */
    static constexpr double WebMercatorMaxLatitude = 85.05112878;

    /**
     * 基准面互转：先归一到 WGS84，再转到目标基准面。
     * from == to 时原值返回。
     */
    static LonLat convert(const LonLat &point, GeoDatum from, GeoDatum to);

    // ---- 单步公式（测试、CLI 详情与验证报告直接引用）----
    static LonLat wgs84ToGcj02(const LonLat &point);
    static LonLat gcj02ToWgs84(const LonLat &point);   ///< 迭代反解，误差 < 1e-7°
    static LonLat gcj02ToBd09(const LonLat &point);
    static LonLat bd09ToGcj02(const LonLat &point);

    /**
     * 经纬度 → Web 墨卡托。
     * |lat| 超过 WebMercatorMaxLatitude 时截断，并把 *clamped 置 true；
     * 调用方必须把截断事实告知用户，不能静默改值。经度不做归一化。
     */
    static WebMercatorPoint toWebMercator(const LonLat &point, bool *clamped = nullptr);
    /** Web 墨卡托 → 经纬度（λ = x/R，φ = atan(sinh(y/R))）。 */
    static LonLat fromWebMercator(const WebMercatorPoint &point);

    /** 显示名："WGS84" / "GCJ02" / "BD09"。 */
    static QString datumName(GeoDatum datum);

    /**
     * GCJ02 算法惯用的「是否在中国境内」矩形判定。
     * 注意这是矩形近似而非国界：港澳台边缘会落在矩形内。
     */
    static bool isInChina(const LonLat &point);

    /** 两点间大圆距离（米），haversine，用于报告坐标偏移量。 */
    static double distanceMeters(const LonLat &a, const LonLat &b);
};

} // namespace core
