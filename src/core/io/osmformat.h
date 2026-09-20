#pragma once

// .osmx 中间格式的全局常量定义（读写双方共享；布局变更必须同步升 kVersion）。
// 完整格式布局见 docs/design/osm-parser-design.md 第 2.2 节。

#include <QtGlobal>

namespace osm::io {

// 文件头 magic，对应字节 "OSMX"——reader 用它快速识别文件类型与校验完整性
inline constexpr quint32 kMagic = 0x4F534D58u;
// 格式版本号：布局变更时 +1；旧版 reader 拒绝读取新版本并明确报错
inline constexpr quint32 kVersion = 1;

} // namespace osm::io
