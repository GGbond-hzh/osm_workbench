// ============================================================================
// osmbinarywriter.h —— .osmx 中间格式写出器
// 所属：src/core/io（osm_core 静态库）
//
// 作用：声明 OsmBinaryWriter::write()：把 OsmData 序列化为 .osmx 二进制。
// 思路：与 reader 成对设计，格式为 magic + version + 分段（header → nodes
//       → ways → relations），基于 QDataStream（Qt_6_5 + LittleEndian）。
// 调用：CLI 的 -o/--output 与 GUI 的 ExportWorker（按输出后缀 .osmx）使用。
// ============================================================================

#pragma once

#include <QString>

class QIODevice;

namespace osm {

class OsmData;

namespace io {

class OsmBinaryWriter
{
public:
    bool write(QIODevice &out, const OsmData &data, QString *error = nullptr);
};

} // namespace io
} // namespace osm
