#include "io/osmbinaryreader.h"
#include "io/osmformat.h"
#include "model/osmdata.h"

#include <QDataStream>
#include <QIODevice>

#include <cstring>

namespace osm::io {

// 统一的失败出口：写入错误原因并返回 false
static bool fail(QString *error, const QString &msg)
{
    if (error)
        *error = msg;
    return false;
}

bool OsmBinaryReader::read(QIODevice &in, OsmData &out, QString *error)
{
    // 1. 校验 magic：快速识别非 .osmx 文件
    char magic[4] = {};
    if (in.read(magic, 4) != 4 || std::memcmp(magic, "OSMX", 4) != 0)
        return fail(error, QStringLiteral("不是有效的 .osmx 文件（magic 校验失败）"));

    // 2. 流设置必须与 writer 一致（LittleEndian + Qt_6_5 版本）
    QDataStream ds(&in);
    ds.setVersion(QDataStream::Qt_6_5);
    ds.setByteOrder(QDataStream::LittleEndian);

    // 3. 校验版本：不匹配直接拒绝，避免用错误布局解析出垃圾数据
    quint32 version = 0;
    ds >> version;
    if (version != kVersion)
        return fail(error, QStringLiteral("不支持的格式版本: %1").arg(version));

    // 4. header：来源文件 + 覆盖范围
    out.clear();
    ds >> out.sourceFile >> out.bounds.valid;
    if (out.bounds.valid)
        ds >> out.bounds.minLat >> out.bounds.minLon >> out.bounds.maxLat >> out.bounds.maxLon;

    // 5. nodes 段：逐元素读取，每步校验流状态，损坏时报告元素序号
    quint64 count = 0;
    ds >> count;
    for (quint64 i = 0; i < count; ++i) {
        Node n;
        ds >> n.id >> n.lat >> n.lon >> n.tags;
        if (ds.status() != QDataStream::Ok)
            return fail(error, QStringLiteral("节点数据损坏（第 %1 个）").arg(i + 1));
        out.nodes.insert(n.id, n);
    }

    // 6. ways 段
    ds >> count;
    for (quint64 i = 0; i < count; ++i) {
        Way w;
        ds >> w.id >> w.nodeIds >> w.tags;
        if (ds.status() != QDataStream::Ok)
            return fail(error, QStringLiteral("路径数据损坏（第 %1 个）").arg(i + 1));
        out.ways.insert(w.id, w);
    }

    // 7. relations 段
    ds >> count;
    for (quint64 i = 0; i < count; ++i) {
        Relation r;
        ds >> r.id >> r.members >> r.tags;
        if (ds.status() != QDataStream::Ok)
            return fail(error, QStringLiteral("关系数据损坏（第 %1 个）").arg(i + 1));
        out.relations.insert(r.id, r);
    }

    return true;
}

} // namespace osm::io
