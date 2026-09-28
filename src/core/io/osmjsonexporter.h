#pragma once

// JSON 调试导出器：把 OsmData 流式导出为人类可读的 JSON。
// 仅用于人工检查与二次处理；写入过程不构建 JSON DOM（分块缓冲直写），
// 内存占用为常量级，可安全导出城市级数据（实测湖北 901 万节点峰值内存 < 100 MB）。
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
