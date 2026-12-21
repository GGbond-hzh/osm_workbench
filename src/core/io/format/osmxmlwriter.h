#pragma once

// ============================================================================
// osmxmlwriter.h —— OSM XML 导出器（流式写出）
// 所属：src/core/io（osm_core 动态库）
//
// 作用：把 OsmData 写回标准 OSM XML 0.6（node/way/relation + 标签），供
//       「导出为 OSM XML」与 MCP 的 layer.export 使用，让编辑后的工作区数据
//       可以保存成 .osm 文件。流式写出，附加内存为常量级缓冲；带进度回调与
//       取消标志，与其它导出器契约一致。
// 思路：按 id 升序输出（节点 → 路径 → 关系），属性值统一做 XML 转义；
//       不写版本号/时间戳等可选元数据，保持输出可直接被 OSM 编辑器与解析器读取。
// 调用：ExportWorker（输出后缀 .osm）；tests/tst_projectworkflow。
// ============================================================================

#include <QString>

#include <atomic>
#include <functional>

class QIODevice;

namespace osm {

class OsmData;

namespace io {

class OsmXmlWriter
{
public:
    bool write(QIODevice &out, const OsmData &data, QString *error = nullptr,
               std::function<void(double)> progress = {},
               std::atomic_bool *cancel = nullptr);
};

} // namespace io
} // namespace osm
