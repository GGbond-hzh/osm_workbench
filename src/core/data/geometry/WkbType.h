// ============================================================================
// core/geometry/WkbType.h —— 几何类型枚举（OGC WKB 类型码）
//
// 取值与 OGC WKB 的 type code 一致（Point=1 … GeometryCollection=7），
// 便于直接对照序列化字节。GEOS 内部的类型 id 顺序不同（LINEARRING 插在
// LineString 与 Polygon 之间），转换在 Geometry::wkbType() 里做。
// 附带的名称互转供 DataSourceURI / SpatiaLite geometry_columns 使用。
// ============================================================================

#pragma once

#include <QtCore/qstring.h>

namespace core {

enum class WkbType {
    Unknown = 0,
    Point = 1,
    LineString = 2,
    Polygon = 3,
    MultiPoint = 4,
    MultiLineString = 5,
    MultiPolygon = 6,
    GeometryCollection = 7,
};

/** OGC 类型名（"Point" / "LineString" …）；Unknown 返回 "Unknown"。 */
inline QString wkbTypeName(WkbType type)
{
    switch (type) {
    case WkbType::Point:              return QStringLiteral("Point");
    case WkbType::LineString:         return QStringLiteral("LineString");
    case WkbType::Polygon:            return QStringLiteral("Polygon");
    case WkbType::MultiPoint:         return QStringLiteral("MultiPoint");
    case WkbType::MultiLineString:    return QStringLiteral("MultiLineString");
    case WkbType::MultiPolygon:       return QStringLiteral("MultiPolygon");
    case WkbType::GeometryCollection: return QStringLiteral("GeometryCollection");
    case WkbType::Unknown:            break;
    }
    return QStringLiteral("Unknown");
}

/**
 * 名称 → 类型（大小写不敏感）。接受 OGC 名与少量别名：
 * "line" → LineString、"collection" → GeometryCollection、"geometry"/"" → Unknown。
 * 末尾的 Z/M/ZM 后缀会被忽略（"POINT ZM" → Point）。
 * @a ok 非空时写入是否识别成功（Unknown 的已知写法也算成功）。
 */
inline WkbType wkbTypeFromName(const QString &name, bool *ok = nullptr)
{
    QString n = name.trimmed().toLower();
    // 维度后缀：collection 以 'n' 结尾，不会被误伤
    if (n.endsWith(QLatin1String("zm")))
        n.chop(2);
    else if (n.endsWith(QLatin1Char('z')) || n.endsWith(QLatin1Char('m')))
        n.chop(1);
    n = n.trimmed();

    if (ok)
        *ok = true;
    if (n.isEmpty() || n == QLatin1String("geometry") || n == QLatin1String("unknown"))
        return WkbType::Unknown;
    if (n == QLatin1String("point"))
        return WkbType::Point;
    if (n == QLatin1String("linestring") || n == QLatin1String("line"))
        return WkbType::LineString;
    if (n == QLatin1String("polygon"))
        return WkbType::Polygon;
    if (n == QLatin1String("multipoint"))
        return WkbType::MultiPoint;
    if (n == QLatin1String("multilinestring"))
        return WkbType::MultiLineString;
    if (n == QLatin1String("multipolygon"))
        return WkbType::MultiPolygon;
    if (n == QLatin1String("geometrycollection") || n == QLatin1String("collection"))
        return WkbType::GeometryCollection;

    if (ok)
        *ok = false;
    return WkbType::Unknown;
}

/** OGC 整数类型码（0=Unknown, 1=Point … 7=GeometryCollection）。 */
inline WkbType wkbTypeFromOgcCode(int code)
{
    if (code < 0 || code > 7)
        return WkbType::Unknown;
    return static_cast<WkbType>(code);
}

} // namespace core
