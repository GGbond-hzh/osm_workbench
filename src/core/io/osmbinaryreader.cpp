// ============================================================================
// osmbinaryreader.cpp —— .osmx 读取实现（含损坏检测与精确定位）
// 所属：src/core/io（osm_core 静态库）
//
// 作用：read() 校验 magic/版本后逐段还原数据；每个元素读取后检查流状态，
//       损坏时报"第 N 个节点/路径/关系"级别的错误；入口先 out.clear()。
// 思路：与 writer 的顺序完全对称；失败时不把半截数据留给调用方
//       （clear + 返回 false + 错误信息）。
// 调用：CLI（.osmx 输入）与 ExportWorker（.osmx 源）调用。
// ============================================================================

#include "io/osmbinaryreader.h"
#include "io/osmformat.h"
#include "model/osmdata.h"

#include <QDataStream>
#include <QIODevice>

#include <cstring>

namespace osm::io {

static bool fail(QString *error, const QString &msg)
{
    if (error)
        *error = msg;
    return false;
}

bool OsmBinaryReader::read(QIODevice &in, OsmData &out, QString *error)
{
    char magic[4] = {};
    if (in.read(magic, 4) != 4 || std::memcmp(magic, "OSMX", 4) != 0)
        return fail(error, QStringLiteral("不是有效的 .osmx 文件（magic 校验失败）"));

    QDataStream ds(&in);
    ds.setVersion(QDataStream::Qt_6_5);
    ds.setByteOrder(QDataStream::LittleEndian);

    quint32 version = 0;
    ds >> version;
    if (version != kVersion)
        return fail(error, QStringLiteral("不支持的格式版本: %1").arg(version));

    out.clear();
    ds >> out.sourceFile >> out.bounds.valid;
    if (out.bounds.valid)
        ds >> out.bounds.minLat >> out.bounds.minLon >> out.bounds.maxLat >> out.bounds.maxLon;

    quint64 count = 0;
    ds >> count;
    for (quint64 i = 0; i < count; ++i) {
        Node n;
        ds >> n.id >> n.lat >> n.lon >> n.tags;
        if (ds.status() != QDataStream::Ok)
            return fail(error, QStringLiteral("节点数据损坏（第 %1 个）").arg(i + 1));
        out.nodes.insert(n.id, n);
    }

    ds >> count;
    for (quint64 i = 0; i < count; ++i) {
        Way w;
        ds >> w.id >> w.nodeIds >> w.tags;
        if (ds.status() != QDataStream::Ok)
            return fail(error, QStringLiteral("路径数据损坏（第 %1 个）").arg(i + 1));
        out.ways.insert(w.id, w);
    }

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
