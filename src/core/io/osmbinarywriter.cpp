#include "io/osmbinarywriter.h"
#include "io/osmformat.h"
#include "model/osmdata.h"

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
        ds << n.id << n.lat << n.lon << n.tags;
    }

    ds << quint64(data.ways.size());
    for (auto it = data.ways.cbegin(); it != data.ways.cend(); ++it) {
        const Way &w = it.value();
        ds << w.id << w.nodeIds << w.tags;
    }

    ds << quint64(data.relations.size());
    for (auto it = data.relations.cbegin(); it != data.relations.cend(); ++it) {
        const Relation &r = it.value();
        ds << r.id << r.members << r.tags;
    }

    if (ds.status() != QDataStream::Ok)
        return fail(error, QStringLiteral("序列化失败"));
    return true;
}

} // namespace osm::io
