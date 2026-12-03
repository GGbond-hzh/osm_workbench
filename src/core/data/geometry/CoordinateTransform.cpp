// ============================================================================
// core/geometry/CoordinateTransform.cpp —— 坐标转换实现
//
// 算法来源：
//   1. WGS84 → GCJ02：公开的偏移量解析式（Krasovsky 1940 椭球
//      a = 6378245.0，第一偏心率平方 ee = 0.00669342162296594323）。
//      偏移量由经纬度的多项式与三个长周期正弦项叠加得到，再按椭球曲率
//      换算成度；境外按矩形近似原值返回。
//   2. GCJ02 → WGS84：没有闭式逆解，用不动点迭代
//      w(k+1) = gcj - (wgs84ToGcj02(w(k)) - w(k))，通常 2–3 次收敛。
//   3. GCJ02 ↔ BD09：官方公布的极坐标变换（z / θ 各加一个微小扰动）。
//   4. EPSG:3857：球体投影 x = R·λ，y = R·ln(tan(π/4 + φ/2))；反解用
//      atan(sinh(y/R))。纬度按 ±85.05112878° 截断，否则 y 发散。
// ============================================================================

#include "data/geometry/CoordinateTransform.h"

#include <algorithm>
#include <cmath>

namespace core {
namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr double kDegree = kPi / 180.0;

// Krasovsky 1940 椭球参数（GCJ02 解析式固定使用）
constexpr double kKrasovskyA = 6378245.0;
constexpr double kKrasovskyEe = 0.00669342162296594323;

// BD09 极坐标扰动里的 3000/180 频率项
constexpr double kPolarFrequency = kPi * 3000.0 / 180.0;

// 地球平均半径（IUGG），仅用于距离/偏移量展示
constexpr double kMeanEarthRadius = 6371008.8;

/** GCJ02 纬度偏移量的原始多项式（x = lon - 105，y = lat - 35，单位度）。 */
double transformLat(double x, double y)
{
    double ret = -100.0 + 2.0 * x + 3.0 * y + 0.2 * y * y + 0.1 * x * y
                 + 0.2 * std::sqrt(std::abs(x));
    ret += (20.0 * std::sin(6.0 * x * kPi) + 20.0 * std::sin(2.0 * x * kPi)) * 2.0 / 3.0;
    ret += (20.0 * std::sin(y * kPi) + 40.0 * std::sin(y / 3.0 * kPi)) * 2.0 / 3.0;
    ret += (160.0 * std::sin(y / 12.0 * kPi) + 320.0 * std::sin(y * kPi / 30.0)) * 2.0 / 3.0;
    return ret;
}

/** GCJ02 经度偏移量的原始多项式。 */
double transformLon(double x, double y)
{
    double ret = 300.0 + x + 2.0 * y + 0.1 * x * x + 0.1 * x * y
                 + 0.1 * std::sqrt(std::abs(x));
    ret += (20.0 * std::sin(6.0 * x * kPi) + 20.0 * std::sin(2.0 * x * kPi)) * 2.0 / 3.0;
    ret += (20.0 * std::sin(x * kPi) + 40.0 * std::sin(x / 3.0 * kPi)) * 2.0 / 3.0;
    ret += (150.0 * std::sin(x / 12.0 * kPi) + 300.0 * std::sin(x / 30.0 * kPi)) * 2.0 / 3.0;
    return ret;
}

/**
 * GCJ02 偏移量（度），不做境外矩形判定。
 *
 * 正算在矩形外用这个值会把坐标推出中国，所以公开接口仍要先判矩形；
 * 但反解迭代必须用无门控的偏移量——否则候选 WGS84 一旦越过矩形边界，
 * 正算返回原值，迭代会在「原值与减去偏移」之间来回振荡，永远不收敛。
 */
LonLat gcj02Offset(const LonLat &point)
{
    const double x = point.lon - 105.0;
    const double y = point.lat - 35.0;
    double dLat = transformLat(x, y);
    double dLon = transformLon(x, y);

    // 椭球曲率：把偏移量（米）换算成经纬度增量（度）
    const double radLat = point.lat * kDegree;
    double magic = std::sin(radLat);
    magic = 1.0 - kKrasovskyEe * magic * magic;
    const double sqrtMagic = std::sqrt(magic);

    dLat = (dLat * 180.0)
           / ((kKrasovskyA * (1.0 - kKrasovskyEe)) / (magic * sqrtMagic) * kPi);
    dLon = (dLon * 180.0)
           / (kKrasovskyA / sqrtMagic * std::cos(radLat) * kPi);
    return { dLon, dLat };
}

} // namespace

LonLat CoordinateTransform::convert(const LonLat &point, GeoDatum from, GeoDatum to)
{
    if (from == to)
        return point;

    // 任何基准面都先归一到 WGS84：BD09 → GCJ02 → WGS84。
    LonLat wgs84 = point;
    if (from == GeoDatum::Bd09)
        wgs84 = gcj02ToWgs84(bd09ToGcj02(point));
    else if (from == GeoDatum::Gcj02)
        wgs84 = gcj02ToWgs84(point);

    if (to == GeoDatum::Wgs84)
        return wgs84;

    // CGCS2000 与 WGS84 的椭球差异只有 0.1 mm 量级，内建转换按同一坐标处理
    if (to == GeoDatum::Cgcs2000)
        return wgs84;

    const LonLat gcj02 = wgs84ToGcj02(wgs84);
    if (to == GeoDatum::Gcj02)
        return gcj02;

    return gcj02ToBd09(gcj02);
}

LonLat CoordinateTransform::wgs84ToGcj02(const LonLat &point)
{
    if (!isInChina(point))
        return point;

    const LonLat offset = gcj02Offset(point);
    return { point.lon + offset.lon, point.lat + offset.lat };
}

LonLat CoordinateTransform::gcj02ToWgs84(const LonLat &point)
{
    // 不动点迭代：w(k+1) = gcj - offset(w(k))。
    // 用无门控的偏移量，避免候选值越过矩形边界时正算返回原值导致振荡
    // （西边界 72.004° 附近曾出现 570 m 的往返误差）。
    LonLat current = point;
    for (int i = 0; i < 10; ++i) {
        const LonLat offset = gcj02Offset(current);
        const LonLat next{ point.lon - offset.lon, point.lat - offset.lat };
        const double step = std::max(std::abs(next.lon - current.lon),
                                     std::abs(next.lat - current.lat));
        current = next;
        if (step < 1e-12)
            break;
    }

    // 矩形边界不可逆：正算会把境内点推出矩形（东/北界），也可能把境外点
    // 留在境外（西/南界）。只有「反解候选在境内，且正算能还原输入」时才
    // 采用候选；否则按「境外 GCJ02 即 WGS84」返回原值。这样两边一致，
    // 也不会把东京、纽约等真正的境外坐标平移几百米。
    //
    // 边界上的点经浮点运算或 8 位小数文本中转后可能落到矩形外一点点，
    // 直接判 isInChina 会误判为境外；这里给边界留 1e-6°（约 0.1 m）的
    // 容差——远小于正算偏移量（约 0.004°），不会把真正的境外点拉进来。
    constexpr double kBoundaryEpsilon = 1e-6;
    const bool clearlyInside =
        current.lon > 72.004 + kBoundaryEpsilon
        && current.lon < 137.8347 - kBoundaryEpsilon
        && current.lat > 0.8293 + kBoundaryEpsilon
        && current.lat < 55.8271 - kBoundaryEpsilon;
    if (clearlyInside) {
        const LonLat forward = wgs84ToGcj02(current);
        if (std::abs(forward.lon - point.lon) <= 1e-9
            && std::abs(forward.lat - point.lat) <= 1e-9)
            return current;
        return point;
    }
    const bool onBoundary =
        current.lon >= 72.004 - kBoundaryEpsilon
        && current.lon <= 137.8347 + kBoundaryEpsilon
        && current.lat >= 0.8293 - kBoundaryEpsilon
        && current.lat <= 55.8271 + kBoundaryEpsilon;
    return onBoundary ? current : point;
}

LonLat CoordinateTransform::gcj02ToBd09(const LonLat &point)
{
    const double x = point.lon;
    const double y = point.lat;
    const double z = std::sqrt(x * x + y * y) + 0.00002 * std::sin(y * kPolarFrequency);
    const double theta = std::atan2(y, x) + 0.000003 * std::cos(x * kPolarFrequency);
    return { z * std::cos(theta) + 0.0065, z * std::sin(theta) + 0.006 };
}

LonLat CoordinateTransform::bd09ToGcj02(const LonLat &point)
{
    const double x = point.lon - 0.0065;
    const double y = point.lat - 0.006;
    const double z = std::sqrt(x * x + y * y) - 0.00002 * std::sin(y * kPolarFrequency);
    const double theta = std::atan2(y, x) - 0.000003 * std::cos(x * kPolarFrequency);
    return { z * std::cos(theta), z * std::sin(theta) };
}

WebMercatorPoint CoordinateTransform::toWebMercator(const LonLat &point, bool *clamped)
{
    if (clamped)
        *clamped = false;

    double lat = point.lat;
    if (lat > WebMercatorMaxLatitude) {
        lat = WebMercatorMaxLatitude;
        if (clamped)
            *clamped = true;
    } else if (lat < -WebMercatorMaxLatitude) {
        lat = -WebMercatorMaxLatitude;
        if (clamped)
            *clamped = true;
    }

    const double x = WebMercatorRadius * point.lon * kDegree;
    const double y = WebMercatorRadius
                     * std::log(std::tan(kPi / 4.0 + lat * kDegree / 2.0));
    return { x, y };
}

LonLat CoordinateTransform::fromWebMercator(const WebMercatorPoint &point)
{
    const double lon = point.x / WebMercatorRadius / kDegree;
    const double lat = std::atan(std::sinh(point.y / WebMercatorRadius)) / kDegree;
    return { lon, lat };
}

QString CoordinateTransform::datumName(GeoDatum datum)
{
    switch (datum) {
    case GeoDatum::Wgs84:
        return QStringLiteral("WGS84");
    case GeoDatum::Gcj02:
        return QStringLiteral("GCJ02");
    case GeoDatum::Bd09:
        return QStringLiteral("BD09");
    case GeoDatum::Cgcs2000:
        return QStringLiteral("CGCS2000");
    }
    return QString();
}

bool CoordinateTransform::isInChina(const LonLat &point)
{
    return !(point.lon < 72.004 || point.lon > 137.8347
             || point.lat < 0.8293 || point.lat > 55.8271);
}

double CoordinateTransform::distanceMeters(const LonLat &a, const LonLat &b)
{
    const double dLat = (b.lat - a.lat) * kDegree;
    const double dLon = (b.lon - a.lon) * kDegree;
    const double sinLat = std::sin(dLat / 2.0);
    const double sinLon = std::sin(dLon / 2.0);
    const double h = sinLat * sinLat
                     + std::cos(a.lat * kDegree) * std::cos(b.lat * kDegree)
                           * sinLon * sinLon;
    return 2.0 * kMeanEarthRadius * std::asin(std::min(1.0, std::sqrt(h)));
}

} // namespace core
