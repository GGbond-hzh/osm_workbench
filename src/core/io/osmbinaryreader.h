#pragma once

// .osmx 二进制中间格式读取器（与 OsmBinaryWriter 对称）。
// 读取时先校验 magic 与 version，再逐元素读取；损坏数据会定位到具体元素并报错。

#include <QString>

class QIODevice;

namespace osm {

class OsmData;

namespace io {

class OsmBinaryReader
{
public:
    // in: 输入流；out: 读取结果（会先被清空）；error: 失败原因（可空）
    bool read(QIODevice &in, OsmData &out, QString *error = nullptr);
};

} // namespace io
} // namespace osm
