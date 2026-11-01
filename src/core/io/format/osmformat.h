// ============================================================================
// osmformat.h —— .osmx 中间格式的常量定义
// 所属：src/core/io（osm_core 静态库）
//
// 作用：定义 .osmx 文件头的 magic（"OSMX"）与版本号 kVersion。
// 思路：读写双方（OsmBinaryWriter / OsmBinaryReader）共用同一份常量，
//       避免"写 1 读 2"式的版本漂移；版本号用于读取时的兼容性校验。
// 调用：#include 于 osmbinarywriter.cpp / osmbinaryreader.cpp。
// ============================================================================

#pragma once

#include <QtGlobal>

namespace osm::io {

// .osmx 文件头 magic，对应字节 "OSMX"
inline constexpr quint32 kMagic = 0x4F534D58u;
inline constexpr quint32 kVersion = 2; // v2 adds per-element UTC timestamps; reader accepts v1.

} // namespace osm::io
