#pragma once

#include "parser/osmparser.h"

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
