// ============================================================================
// core/geometry/WkbType.h —— 几何类型枚举（OGC WKB 类型码）
//
// 取值与 OGC WKB 的 type code 一致（Point=1 … GeometryCollection=7），
// 便于直接对照序列化字节。GEOS 内部的类型 id 顺序不同（LINEARRING 插在
// LineString 与 Polygon 之间），转换在 Geometry::wkbType() 里做。
// ============================================================================

#pragma once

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

} // namespace core
