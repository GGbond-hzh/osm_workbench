#pragma once

#include <QtGlobal>

namespace osm::io {

// .osmx 文件头 magic，对应字节 "OSMX"
inline constexpr quint32 kMagic = 0x4F534D58u;
inline constexpr quint32 kVersion = 1;

} // namespace osm::io
