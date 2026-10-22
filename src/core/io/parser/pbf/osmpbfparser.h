// ============================================================================
// osmpbfparser.h —— OSM PBF（.pbf）解析器 PbfOsmParser
// 所属：src/core/parser/pbf（osm_core 静态库）
//
// 作用：声明 PbfOsmParser：把 PBF 二进制流解析为 OsmData。
// 思路：不引入 protobuf 库，手写 wire 格式解码；解压复用 Qt 自带 zlib；
//       同时支持普通节点与稠密节点（DenseNodes，delta 编码）两条路径。
// 调用：由 OsmParser::createForPath() 在扩展名为 .pbf 时创建。
// ============================================================================

#pragma once

#include "io/parser/osmparser.h"

namespace osm {

// [改动] 新增：OSM PBF 二进制格式解析器（.osm.pbf / .pbf）
// 实现方式：手写 protobuf wire 格式解析 + 使用 Qt 自带 zlib（Qt6::ZlibPrivate）解压数据块，
// 不引入外部 protobuf 库，减少依赖。支持的压缩：raw 与 zlib（Geofabrik 默认）。
class PbfOsmParser : public OsmParser
{
public:
    bool parse(QIODevice &in, OsmData &out, QString *error,
               std::function<void(double)> progress = {},
               std::atomic_bool *cancel = nullptr) override;
};

} // namespace osm
