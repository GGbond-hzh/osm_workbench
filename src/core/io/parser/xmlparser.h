// ============================================================================
// xmlparser.h —— OSM XML（.osm）解析器 XmlOsmParser
// 所属：src/core/parser（osm_core 静态库）
//
// 作用：声明 XmlOsmParser：把 .osm XML 流解析为 OsmData。
// 思路：基于 Qt 的 QXmlStreamReader 单遍流式扫描，不构建 DOM 树；
//       内部用 Context 状态机跟踪当前处于 node / way / relation 哪个元素。
// 调用：由 OsmParser::createForPath() 在扩展名为 .osm 时创建；
//       使用方为 CLI / ParseWorker / ExportWorker。
// ============================================================================

#pragma once

#include "io/parser/osmparser.h"

namespace osm {

class XmlOsmParser : public OsmParser
{
public:
    bool parse(QIODevice &in, OsmData &out, QString *error,
               std::function<void(double)> progress = {},
               std::atomic_bool *cancel = nullptr) override;
};

} // namespace osm
