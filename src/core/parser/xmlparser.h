#pragma once

// OSM XML 格式解析器：基于 QXmlStreamReader 的单遍流式解析。
// 不整读 DOM——数据边读边入库，内存占用不随文件大小线性放大。
// 支持进度回调（characterOffset/文件大小）与原子取消标志（GUI 后台线程使用）。

#include "parser/osmparser.h"

namespace osm {

class XmlOsmParser : public OsmParser
{
public:
    // 实现见 xmlparser.cpp；行为契约同 OsmParser 接口文档
    bool parse(QIODevice &in, OsmData &out, QString *error,
               std::function<void(double)> progress = {},
               std::atomic_bool *cancel = nullptr) override;
};

} // namespace osm
