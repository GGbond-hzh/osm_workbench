#include "io/osmbinarywriter.h"
#include "io/osmformat.h"
#include "model/osmdata.h"

#include <QDataStream>
#include <QIODevice>

namespace osm::io {

// 统一的失败出口：写入错误原因并返回 false
static bool fail(QString *error, const QString &msg)
{
    if (error)
        *error = msg;
    return false;
}

bool OsmBinaryWriter::write(QIODevice &out, const OsmData &data, QString *error)
{
    // 1. 文件头：magic 以裸字节写出，供 reader 最先校验
    const char magic[4] = {'O', 'S', 'M', 'X'};
    if (out.write(magic, 4) != 4)
        return fail(error, QStringLiteral("无法写入文件头"));

    // 2. 流设置：LittleEndian + Qt_6_5 版本，保证跨平台/跨 Qt 版本字节一致
    QDataStream ds(&out);
    ds.setVersion(QDataStream::Qt_6_5);
    ds.setByteOrder(QDataStream::LittleEndian);

    // 3. header：格式版本 + 来源文件 + 覆盖范围（bounds 可选）
    ds << quint32(kVersion);
    ds << data.sourceFile << data.bounds.valid;
    if (data.bounds.valid)
        ds << data.bounds.minLat << data.bounds.minLon << data.bounds.maxLat << data.bounds.maxLon;

    // 4. nodes 段：数量 + 逐个节点（id/坐标/标签）
    ds << quint64(data.nodes.size());
    for (auto it = data.nodes.cbegin(); it != data.nodes.cend(); ++it) {
        const Node &n = it.value();
        ds << n.id << n.lat << n.lon << n.tags;
    }

    // 5. ways 段：数量 + 逐个路径（id/节点序列/标签）
    ds << quint64(data.ways.size());
    for (auto it = data.ways.cbegin(); it != data.ways.cend(); ++it) {
        const Way &w = it.value();
        ds << w.id << w.nodeIds << w.tags;
    }

    // 6. relations 段：数量 + 逐个关系（id/成员/标签）
    ds << quint64(data.relations.size());
    for (auto it = data.relations.cbegin(); it != data.relations.cend(); ++it) {
        const Relation &r = it.value();
        ds << r.id << r.members << r.tags;
    }

    // 7. 流状态校验（磁盘写满等异常会在此暴露）
    if (ds.status() != QDataStream::Ok)
        return fail(error, QStringLiteral("序列化失败"));
    return true;
}

} // namespace osm::io
