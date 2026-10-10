#pragma once

// ============================================================================
// osmjsonexporter.h —— JSON 调试导出器（流式写出）
// 所属：src/core/io（osm_core 静态库）
//
// 作用：声明 OsmJsonExporter::write()：把 OsmData 导出为人类可读的紧凑 JSON
//       （nodes/ways/relations 三段，含 tags），供人工检查与二次处理。
// 思路：流式实现——分块缓冲直写，不构建 JSON DOM，写出器自身附加内存为
//       常量级（256 KB 缓冲）；带进度回调与取消标志，与解析器契约一致。
// 调用：CLI 的 --json 与 GUI 的 ExportWorker（按输出后缀 .json）使用。
// ============================================================================
//
// 输出为紧凑 JSON（无缩进），结构：
//   {source_file, nodes:[{id,lat,lon,tags:[{k,v}]}], ways:[{id,nds,tags}], relations:[{id,members,tags}]}

#include <QString>

#include <atomic>
#include <functional>

class QIODevice;

namespace osm {

class OsmData;

namespace io {

class OsmJsonExporter
{
public:
    // out: 输出流；data: 待导出的数据；error: 失败原因（可空）
    // progress: 写入进度回调 [0,1]，按已写元素/总元素节流上报，成功结束必达 1.0（可空）
    // cancel: 原子取消标志，逐元素检查（可空）
    bool write(QIODevice &out, const OsmData &data, QString *error = nullptr,
               std::function<void(double)> progress = {},
               std::atomic_bool *cancel = nullptr);
};

} // namespace io
} // namespace osm
