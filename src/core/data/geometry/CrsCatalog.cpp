// ============================================================================
// CrsCatalog.cpp —— 内建坐标参考系统目录与投影正反算
//
// 投影公式按 EPSG Guidance Note 7-2 / Snyder 的椭球级数实现：
//   · Web Mercator：球体 R=6378137（EPSG:3857）；
//   · Mercator：椭球等角墨卡托（EPSG:3395）；
//   · Transverse Mercator：椭球横轴墨卡托 6 阶级数（UTM 与高斯-克吕格）。
// 与 PROJ 的对照数据见 docs/reports/coord-transform-validation.md。
// ============================================================================

#include "CrsCatalog.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace core {
namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr double kDeg = kPi / 180.0;

struct Ellipsoid
{
    double a = 6378137.0;
    double f = 1.0 / 298.257223563;
};

Ellipsoid ellipsoidFor(GeoDatum datum)
{
    // CGCS2000 用 GRS80；其余基准面共用 WGS84 椭球（GCJ02/BD09 不做投影）
    if (datum == GeoDatum::Cgcs2000)
        return { 6378137.0, 1.0 / 298.257222101 };
    return {};
}

double eccentricitySquared(const Ellipsoid &ell)
{
    return ell.f * (2.0 - ell.f);
}

/** 子午线弧长 M（Snyder 3-21）。 */
double meridianArc(const Ellipsoid &ell, double phi)
{
    const double e2 = eccentricitySquared(ell);
    const double e4 = e2 * e2;
    const double e6 = e4 * e2;
    return ell.a
           * ((1.0 - e2 / 4.0 - 3.0 * e4 / 64.0 - 5.0 * e6 / 256.0) * phi
              - (3.0 * e2 / 8.0 + 3.0 * e4 / 32.0 + 45.0 * e6 / 1024.0) * std::sin(2.0 * phi)
              + (15.0 * e4 / 256.0 + 45.0 * e6 / 1024.0) * std::sin(4.0 * phi)
              - (35.0 * e6 / 3072.0) * std::sin(6.0 * phi));
}

double normalizeDeltaLon(double d)
{
    while (d > kPi) d -= 2.0 * kPi;
    while (d < -kPi) d += 2.0 * kPi;
    return d;
}

CrsPoint transverseMercatorForward(const Ellipsoid &ell, const CrsSpec &crs, const LonLat &point)
{
    if (!std::isfinite(point.lon) || !std::isfinite(point.lat))
        return {};
    // 横轴墨卡托在极区发散；与 PROJ 一样把纬度限制在 ±89.9999°
    const double lat = std::clamp(point.lat, -89.9999, 89.9999);
    const double e2 = eccentricitySquared(ell);
    const double ep2 = e2 / (1.0 - e2);
    const double phi = lat * kDeg;
    const double dLam = normalizeDeltaLon((point.lon - crs.centralMeridian) * kDeg);
    const double sinPhi = std::sin(phi), cosPhi = std::cos(phi), tanPhi = std::tan(phi);
    const double N = ell.a / std::sqrt(1.0 - e2 * sinPhi * sinPhi);
    const double T = tanPhi * tanPhi;
    const double C = ep2 * cosPhi * cosPhi;
    const double A = dLam * cosPhi;
    const double M = meridianArc(ell, phi);
    const double M0 = meridianArc(ell, crs.latitudeOfOrigin * kDeg);
    const double A2 = A * A, A3 = A2 * A, A4 = A2 * A2, A5 = A4 * A, A6 = A3 * A3;
    const double x = crs.falseEasting
                     + crs.scaleFactor * N
                           * (A + (1.0 - T + C) * A3 / 6.0
                              + (5.0 - 18.0 * T + T * T + 72.0 * C - 58.0 * ep2) * A5 / 120.0);
    const double y = crs.falseNorthing
                     + crs.scaleFactor
                           * (M - M0
                              + N * tanPhi
                                    * (A2 / 2.0
                                       + (5.0 - T + 9.0 * C + 4.0 * C * C) * A4 / 24.0
                                       + (61.0 - 58.0 * T + T * T + 600.0 * C - 330.0 * ep2)
                                             * A6 / 720.0));
    return { x, y };
}

LonLat transverseMercatorInverse(const Ellipsoid &ell, const CrsSpec &crs, const CrsPoint &point)
{
    const double e2 = eccentricitySquared(ell);
    const double ep2 = e2 / (1.0 - e2);
    const double e1 = (1.0 - std::sqrt(1.0 - e2)) / (1.0 + std::sqrt(1.0 - e2));
    const double M0 = meridianArc(ell, crs.latitudeOfOrigin * kDeg);
    const double M = M0 + (point.y - crs.falseNorthing) / crs.scaleFactor;
    const double mu = M / (ell.a * (1.0 - e2 / 4.0 - 3.0 * e2 * e2 / 64.0
                                    - 5.0 * e2 * e2 * e2 / 256.0));
    const double phi1 = mu + (3.0 * e1 / 2.0 - 27.0 * e1 * e1 * e1 / 32.0) * std::sin(2.0 * mu)
                        + (21.0 * e1 * e1 / 16.0 - 55.0 * e1 * e1 * e1 * e1 / 32.0)
                              * std::sin(4.0 * mu)
                        + (151.0 * e1 * e1 * e1 / 96.0) * std::sin(6.0 * mu)
                        + (1097.0 * e1 * e1 * e1 * e1 / 512.0) * std::sin(8.0 * mu);
    const double sinPhi1 = std::sin(phi1), cosPhi1 = std::cos(phi1), tanPhi1 = std::tan(phi1);
    const double C1 = ep2 * cosPhi1 * cosPhi1;
    const double T1 = tanPhi1 * tanPhi1;
    const double N1 = ell.a / std::sqrt(1.0 - e2 * sinPhi1 * sinPhi1);
    const double R1 = ell.a * (1.0 - e2)
                      / std::pow(1.0 - e2 * sinPhi1 * sinPhi1, 1.5);
    const double D = (point.x - crs.falseEasting) / (N1 * crs.scaleFactor);
    const double D2 = D * D, D3 = D2 * D, D4 = D2 * D2, D5 = D4 * D, D6 = D3 * D3;
    const double phi = phi1
                       - (N1 * tanPhi1 / R1)
                             * (D2 / 2.0
                                - (5.0 + 3.0 * T1 + 10.0 * C1 - 4.0 * C1 * C1 - 9.0 * ep2)
                                      * D4 / 24.0
                                + (61.0 + 90.0 * T1 + 298.0 * C1 + 45.0 * T1 * T1
                                   - 252.0 * ep2 - 3.0 * C1 * C1)
                                      * D6 / 720.0);
    const double lam = crs.centralMeridian * kDeg
                       + (D - (1.0 + 2.0 * T1 + C1) * D3 / 6.0
                          + (5.0 - 2.0 * C1 + 28.0 * T1 - 3.0 * C1 * C1 + 8.0 * ep2
                             + 24.0 * T1 * T1)
                                * D5 / 120.0)
                             / cosPhi1;

    // 级数反算在带边缘有厘米级残差，再用正算做两次牛顿式修正：
    // 用局部子午/纬圈每度弧长把剩余位移换回度，迭代到毫米以下。
    LonLat result{ lam / kDeg, phi / kDeg };
    for (int i = 0; i < 3; ++i) {
        const CrsPoint check = transverseMercatorForward(ell, crs, result);
        const double dx = point.x - check.x;
        const double dy = point.y - check.y;
        if (std::hypot(dx, dy) < 1e-6)
            break;
        const double latRad = result.lat * kDeg;
        const double sinLat = std::sin(latRad);
        const double w = 1.0 - e2 * sinLat * sinLat;
        const double metersPerDegLat = ell.a * (1.0 - e2) / std::pow(w, 1.5) * kDeg;
        const double metersPerDegLon = ell.a * std::cos(latRad) / std::sqrt(w) * kDeg;
        result.lat += dy / (metersPerDegLat * crs.scaleFactor);
        result.lon += dx / std::max(1e-9, metersPerDegLon * crs.scaleFactor);
    }
    return result;
}

CrsPoint mercatorForward(const Ellipsoid &ell, const CrsSpec &crs, const LonLat &point)
{
    const double e2 = eccentricitySquared(ell);
    const double e = std::sqrt(e2);
    const double lat = std::clamp(point.lat, -89.9999, 89.9999);
    const double phi = lat * kDeg;
    const double sinPhi = std::sin(phi);
    const double x = crs.falseEasting + crs.scaleFactor * ell.a * point.lon * kDeg;
    const double y = crs.falseNorthing
                     + crs.scaleFactor * ell.a
                           * std::log(std::tan(kPi / 4.0 + phi / 2.0)
                                      * std::pow((1.0 - e * sinPhi) / (1.0 + e * sinPhi),
                                                 e / 2.0));
    return { x, y };
}

LonLat mercatorInverse(const Ellipsoid &ell, const CrsSpec &crs, const CrsPoint &point)
{
    const double e2 = eccentricitySquared(ell);
    const double e = std::sqrt(e2);
    const double lon = (point.x - crs.falseEasting) / (crs.scaleFactor * ell.a) / kDeg;
    const double t = std::exp(-(point.y - crs.falseNorthing) / (crs.scaleFactor * ell.a));
    double phi = kPi / 2.0 - 2.0 * std::atan(t);
    for (int i = 0; i < 8; ++i) {
        const double sinPhi = std::sin(phi);
        phi = kPi / 2.0
              - 2.0 * std::atan(t * std::pow((1.0 - e * sinPhi) / (1.0 + e * sinPhi), e / 2.0));
    }
    return { lon, phi / kDeg };
}

void addGeographic(QVector<CrsSpec> &list, const QString &authId, const QString &name,
                   GeoDatum datum)
{
    CrsSpec spec;
    spec.authId = authId;
    spec.name = name;
    spec.kind = CrsKind::Geographic;
    spec.datum = datum;
    list.append(spec);
}

CrsSpec projected(const QString &authId, const QString &name, GeoDatum datum,
                  ProjectionMethod method)
{
    CrsSpec spec;
    spec.authId = authId;
    spec.name = name;
    spec.kind = CrsKind::Projected;
    spec.datum = datum;
    spec.method = method;
    return spec;
}

QVector<CrsSpec> buildCatalog()
{
    QVector<CrsSpec> list;
    addGeographic(list, QStringLiteral("EPSG:4326"),
                  QStringLiteral("WGS84 经纬度（EPSG:4326）"), GeoDatum::Wgs84);
    addGeographic(list, QStringLiteral("EPSG:4490"),
                  QStringLiteral("CGCS2000 经纬度（EPSG:4490）"), GeoDatum::Cgcs2000);
    addGeographic(list, QStringLiteral("GCJ02"),
                  QStringLiteral("GCJ02 火星坐标"), GeoDatum::Gcj02);
    addGeographic(list, QStringLiteral("BD09"),
                  QStringLiteral("BD09 百度坐标"), GeoDatum::Bd09);

    CrsSpec web = projected(QStringLiteral("EPSG:3857"),
                            QStringLiteral("Web 墨卡托（EPSG:3857）"), GeoDatum::Wgs84,
                            ProjectionMethod::WebMercator);
    list.append(web);
    list.append(projected(QStringLiteral("EPSG:3395"),
                          QStringLiteral("World Mercator（EPSG:3395）"), GeoDatum::Wgs84,
                          ProjectionMethod::Mercator));

    // WGS84 / UTM 1–60 带（南北半球）
    for (int zone = 1; zone <= 60; ++zone) {
        CrsSpec north = projected(QStringLiteral("EPSG:%1").arg(32600 + zone),
                                  QStringLiteral("WGS84 / UTM %1N 带").arg(zone),
                                  GeoDatum::Wgs84, ProjectionMethod::TransverseMercator);
        north.centralMeridian = zone * 6.0 - 183.0;
        north.scaleFactor = 0.9996;
        north.falseEasting = 500000.0;
        list.append(north);

        CrsSpec south = north;
        south.authId = QStringLiteral("EPSG:%1").arg(32700 + zone);
        south.name = QStringLiteral("WGS84 / UTM %1S 带").arg(zone);
        south.falseNorthing = 10000000.0;
        list.append(south);
    }

    // CGCS2000 / 3° 高斯-克吕格，CM 75E–135E（EPSG:4534–4554）
    for (int cm = 75, code = 4534; cm <= 135; cm += 3, ++code) {
        CrsSpec gk = projected(QStringLiteral("EPSG:%1").arg(code),
                               QStringLiteral("CGCS2000 / 3° 高斯-克吕格 CM %1E").arg(cm),
                               GeoDatum::Cgcs2000, ProjectionMethod::TransverseMercator);
        gk.centralMeridian = cm;
        gk.scaleFactor = 1.0;
        gk.falseEasting = 500000.0;
        list.append(gk);
    }
    return list;
}

} // namespace

const QVector<CrsSpec> &crsCatalog()
{
    static const QVector<CrsSpec> catalog = buildCatalog();
    return catalog;
}

const CrsSpec *findCrs(const QString &authId)
{
    for (const auto &crs : crsCatalog())
        if (crs.authId.compare(authId, Qt::CaseInsensitive) == 0)
            return &crs;
    return nullptr;
}

QString crsDisplayName(const QString &authId)
{
    if (const CrsSpec *crs = findCrs(authId))
        return crs->name;
    return authId;
}

bool toCrs(const CrsSpec &crs, const LonLat &wgs84, CrsPoint *out, bool *clamped)
{
    if (!out)
        return false;
    if (clamped)
        *clamped = false;
    if (!std::isfinite(wgs84.lon) || !std::isfinite(wgs84.lat))
        return false;

    const LonLat target = CoordinateTransform::convert(wgs84, GeoDatum::Wgs84, crs.datum);
    if (!crs.isProjected()) {
        out->x = target.lon;
        out->y = target.lat;
        return true;
    }

    const Ellipsoid ell = ellipsoidFor(crs.datum);
    switch (crs.method) {
    case ProjectionMethod::WebMercator: {
        const WebMercatorPoint point = CoordinateTransform::toWebMercator(
            LonLat{ target.lon, target.lat }, clamped);
        out->x = point.x;
        out->y = point.y;
        return true;
    }
    case ProjectionMethod::Mercator: {
        const CrsPoint point = mercatorForward(ell, crs, target);
        out->x = point.x;
        out->y = point.y;
        return true;
    }
    case ProjectionMethod::TransverseMercator: {
        const CrsPoint point = transverseMercatorForward(ell, crs, target);
        out->x = point.x;
        out->y = point.y;
        return true;
    }
    case ProjectionMethod::None:
        break;
    }
    return false;
}

bool fromCrs(const CrsSpec &crs, const CrsPoint &point, LonLat *out)
{
    if (!out)
        return false;
    if (!std::isfinite(point.x) || !std::isfinite(point.y))
        return false;

    LonLat target;
    if (!crs.isProjected()) {
        target = { point.x, point.y };
    } else {
        const Ellipsoid ell = ellipsoidFor(crs.datum);
        switch (crs.method) {
        case ProjectionMethod::WebMercator:
            target = CoordinateTransform::fromWebMercator({ point.x, point.y });
            break;
        case ProjectionMethod::Mercator:
            target = mercatorInverse(ell, crs, point);
            break;
        case ProjectionMethod::TransverseMercator:
            target = transverseMercatorInverse(ell, crs, point);
            break;
        case ProjectionMethod::None:
            return false;
        }
    }
    *out = CoordinateTransform::convert(target, crs.datum, GeoDatum::Wgs84);
    return true;
}

} // namespace core
