// ============================================================================
// osmbinaryreader.h —— .osmx 中间格式读取器
// 所属：src/core/io（osm_core 静态库）
//
// 作用：声明 OsmBinaryReader::read()：把 .osmx 二进制还原为 OsmData。
// 思路：与 writer 成对；先校验 magic 与版本号，再按段读入，供"避免重新
//       解析原始大文件"的快速路径使用。
// 调用：CLI（输入为 .osmx 时）与 GUI 的 ExportWorker（导出源为 .osmx 时）。
// ============================================================================

#pragma once

#include <QString>

class QIODevice;

namespace osm {

class OsmData;

namespace io {

class OsmBinaryReader
{
public:
    bool read(QIODevice &in, OsmData &out, QString *error = nullptr);
};

} // namespace io
} // namespace osm
