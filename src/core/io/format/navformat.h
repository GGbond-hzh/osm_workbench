// ============================================================================
// io/format/navformat.h —— 标准化导航数据格式 .osmnav 的公共常量
// 所属：src/core/io/format（osm_core 静态库）
//
// 作用：固定文件幻数、版本、定长头大小、记录幻数与扩展名。写入器
//       NavWriter 与读取器 NavReader 共用这一份定义，避免版本漂移。
// 思路：.osmnav 是面向导航消费的派生格式，不是 OSM 全量归档。文件由
//       「256 字节定长头 + 元数据段 + 路网记录段 + POI 记录段 +
//       ID 偏移索引 + 名称倒排索引」组成，所有整数和浮点数均为 LittleEndian。
// 调用：NavData 构建器、NavWriter、NavReader 与导航格式测试。
// ============================================================================

#pragma once

#include <QtGlobal>
#include <QString>

namespace osm::nav {

// 文件头 magic：OSMNAV 后跟 CRLF，既便于文本工具识别，也能避免把随机文件
// 误当成合法格式。
inline constexpr char kFileMagic[8] = {'O', 'S', 'M', 'N', 'A', 'V', '\r', '\n'};
inline constexpr quint16 kFormatVersion = 1;
inline constexpr quint16 kHeaderSize = 256;

// 每条记录以「outerLength(u32) + record payload」写入；payload 再以记录幻数
// 开头，读到错误位置时能立即发现，而不是把另一类记录解析成路网/POI。
inline constexpr quint32 kRoadRecordMagic = 0x52444E31u; // "RDN1"
inline constexpr quint32 kPoiRecordMagic = 0x504F4931u;  // "POI1"
inline constexpr quint16 kRecordVersion = 1;

// 固定头标志。目前只定义「范围有效」与「记录已按 ID 规范排序」，后续版本
// 可以扩展压缩、额外索引等能力；未知位必须忽略而不是拒绝整个文件。
inline constexpr quint32 kHeaderFlagBoundsValid = 0x00000001u;
inline constexpr quint32 kHeaderFlagCanonicalOrder = 0x00000002u;

// 坐标系与投影枚举。v1 只写 EPSG:4326、经度在前的地理坐标；字段先固定下来，
// 后续增加投影时读取器可以通过 crs/projection 字段明确拒绝或转换。
inline constexpr quint32 kCrsWgs84 = 4326;
inline constexpr quint8 kAxisOrderLonLat = 0;
inline constexpr quint8 kProjectionNone = 0;
inline constexpr quint8 kProjectionWebMercator = 1;

inline QString fileExtension()
{
    return QStringLiteral("osmnav");
}

} // namespace osm::nav
