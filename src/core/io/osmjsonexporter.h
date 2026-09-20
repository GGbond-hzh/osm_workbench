#pragma once

// JSON 调试导出器：把 OsmData 全量导出为人类可读的 JSON。
// 仅用于人工检查与二次处理；全量 QJsonDocument 构建会占用与数据同量级的内存，
// 大文件请优先使用 .osmx 二进制中间格式。

#include <QString>

class QIODevice;

namespace osm {

class OsmData;

namespace io {

class OsmJsonExporter
{
public:
    // out: 输出流；data: 待导出的数据；error: 失败原因（可空）
    bool write(QIODevice &out, const OsmData &data, QString *error = nullptr);
};

} // namespace io
} // namespace osm
