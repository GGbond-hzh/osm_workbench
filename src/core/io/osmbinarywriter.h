#pragma once

// .osmx 二进制中间格式写入器。
// 输出布局：magic(4B) + version(quint32, LE) + header(sourceFile/bounds)
//           + nodes 段 + ways 段 + relations 段（每段 = 数量 + 逐个元素）。
// 使用 QDataStream（LittleEndian、Qt_6_5 版本）保证跨平台字节一致。

#include <QString>

class QIODevice;

namespace osm {

class OsmData;

namespace io {

class OsmBinaryWriter
{
public:
    // out: 输出流；data: 待写入的完整数据；error: 失败原因（可空）
    bool write(QIODevice &out, const OsmData &data, QString *error = nullptr);
};

} // namespace io
} // namespace osm
