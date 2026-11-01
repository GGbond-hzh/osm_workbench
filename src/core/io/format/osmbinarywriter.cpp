// ============================================================================
// osmbinarywriter.cpp —— .osmx 写出实现（顺序流式序列化）
// 所属：src/core/io（osm_core 静态库）
//
// 作用：write() 按"magic → 版本 → 头段（来源/范围）→ 三段元素列表"顺序
//       写出，每段先写计数再写逐元素数据；末尾校验 QDataStream::status()。
// 思路：直接顺序写、无中间缓冲，写失败时返回 false 并输出错误原因；
//       元素结构体的 << 运算符定义在 model/element.h，读写格式天然一致。
// 调用：CLI（-o）与 ExportWorker 调用；调用方负责先在 OsmData 中填好数据。
// ============================================================================

#include "io/format/osmbinarywriter.h"
#include "io/format/osmformat.h"
#include "data/osm/osmdata.h"

#include <QDataStream>
#include <QIODevice>

namespace osm::io {

static bool fail(QString *error, const QString &msg)
{
    if (error)
        *error = msg;
    return false;
}

bool OsmBinaryWriter::write(QIODevice &out, const OsmData &data, QString *error)
{
    const char magic[4] = {'O', 'S', 'M', 'X'};
    if (out.write(magic, 4) != 4)
        return fail(error, QStringLiteral("无法写入文件头"));

    QDataStream ds(&out);
    ds.setVersion(QDataStream::Qt_6_5);
    ds.setByteOrder(QDataStream::LittleEndian);

    ds << quint32(kVersion);
    ds << data.sourceFile << data.bounds.valid;
    if (data.bounds.valid)
        ds << data.bounds.minLat << data.bounds.minLon << data.bounds.maxLat << data.bounds.maxLon;

    ds << quint64(data.nodes.size());
    for (auto it = data.nodes.cbegin(); it != data.nodes.cend(); ++it) {
        const Node &n = it.value();
        ds << n.id << n.lat << n.lon << n.tags << n.timestampMs;
    }

    ds << quint64(data.ways.size());
    for (auto it = data.ways.cbegin(); it != data.ways.cend(); ++it) {
        const Way &w = it.value();
        ds << w.id << w.nodeIds << w.tags << w.timestampMs;
    }

    ds << quint64(data.relations.size());
    for (auto it = data.relations.cbegin(); it != data.relations.cend(); ++it) {
        const Relation &r = it.value();
        ds << r.id << r.members << r.tags << r.timestampMs;
    }

    if (ds.status() != QDataStream::Ok)
        return fail(error, QStringLiteral("序列化失败"));
    return true;
}

} // namespace osm::io
