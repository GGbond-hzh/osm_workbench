// ============================================================================
// osmpbfparser.cpp —— PBF 解析实现：protobuf wire 解码 + zlib 解压 + delta 还原
// 所属：src/core/parser/pbf（osm_core 静态库）
//
// 作用：解析 PBF 物理结构（4 字节大端长度 + BlobHeader + Blob）与
//       PrimitiveBlock（字符串表 / PrimitiveGroup / Node / DenseNodes /
//       Way / Relation），产出 OsmData。
// 思路：匿名命名空间内自底向上实现：Cursor（varint/tag/bytes/skip）→
//       zigzag / packed 解码 → 各 message 解析函数 → 主循环按块分发；
//       DenseNodes 的 id/lat/lon 与 way 的 refs 为 delta 编码需前缀和还原；
//       仅识别 raw 与 zlib 两种压缩，lzma/bzip2/lz4/zstd 明确报"不支持"。
// 调用：经工厂创建后被三处调用方使用；进度按 in.pos()/文件大小上报。
// ============================================================================

#include "io/parser/pbf/osmpbfparser.h"
#include "data/osm/osmdata.h"

#include <QIODevice>
#include <QVector>
#include <QByteArrayView>

#include <zlib.h>

#include <cstring>

namespace osm {

namespace {

// ==================== [改动] 新增：protobuf wire 格式解析工具 ====================
// PBF 文件基于 protobuf 编码，这里手写最小解析（varint / tag / length-delimited），
// 避免引入完整的 protobuf 库。

struct Cursor
{
    const char *data = nullptr;
    int size = 0;
    int pos = 0;

    bool atEnd() const { return pos >= size; }

    // 读取一个 varint（base-128，7 位一组，高位为 1 表示继续）
    bool readVarint(quint64 &out)
    {
        out = 0;
        int shift = 0;
        while (pos < size) {
            const quint8 b = quint8(data[pos++]);
            out |= quint64(b & 0x7F) << shift;
            if ((b & 0x80) == 0)
                return true;
            shift += 7;
            if (shift >= 70)
                return false;
        }
        return false;
    }

    // 读取字段 tag：field number = tag >> 3，wire type = tag & 7
    bool readTag(int &field, int &wire)
    {
        quint64 tag = 0;
        if (!readVarint(tag))
            return false;
        field = int(tag >> 3);
        wire = int(tag & 0x07);
        return field > 0 && wire >= 0 && wire <= 5;
    }

    // 读取 length-delimited 字段的 payload（wire type 2）
    bool readBytes(const char *&payload, int &len)
    {
        quint64 n = 0;
        if (!readVarint(n))
            return false;
        if (n > quint64(size - pos))
            return false;
        payload = data + pos;
        len = int(n);
        pos += len;
        return true;
    }

    // 跳过当前字段（按 wire type）
    bool skip(int wire)
    {
        switch (wire) {
        case 0: { quint64 v = 0; return readVarint(v); }
        case 1: if (pos + 8 > size) return false; pos += 8; return true;
        case 2: { const char *p = nullptr; int n = 0; return readBytes(p, n); }
        case 5: if (pos + 4 > size) return false; pos += 4; return true;
        default: return false;
        }
    }
};

// sint64 使用 zigzag 编码：解码 = (n >> 1) ^ -(n & 1)
qint64 zigzagDecode(quint64 n)
{
    return qint64(n >> 1) ^ -qint64(n & 1);
}

bool fail(QString *error, const QString &msg)
{
    if (error)
        *error = msg;
    return false;
}

// 解析 packed 字段 payload 中的 varint 序列
void parsePackedVarints(const char *data, int len, QVector<quint64> &out)
{
    Cursor c{data, len, 0};
    quint64 v = 0;
    while (c.readVarint(v))
        out.append(v);
}

// 解析 packed sint64（先读 varint，再 zigzag 解码）
void parsePackedSint64(const char *data, int len, QVector<qint64> &out)
{
    Cursor c{data, len, 0};
    quint64 v = 0;
    while (c.readVarint(v))
        out.append(zigzagDecode(v));
}

// [改动] 新增：zlib 解压（PBF 数据块默认使用 zlib 压缩，RFC 1950 格式）
QByteArray zlibInflate(const char *data, int len, qint64 expected, QString *error)
{
    z_stream zs;
    std::memset(&zs, 0, sizeof(zs));
    zs.next_in = reinterpret_cast<Bytef *>(const_cast<char *>(data));
    zs.avail_in = uInt(len);

    if (inflateInit(&zs) != Z_OK)
        return fail(error, QStringLiteral("zlib 初始化失败")), QByteArray();

    QByteArray out;
    const qint64 reserve = (expected > 0 && expected < (qint64(1) << 30))
                               ? expected
                               : qint64(len) * 4;
    out.reserve(int(qMin<qint64>(reserve, qint64(1) << 30)));

    char buf[64 * 1024];
    int ret = Z_OK;
    do {
        zs.next_out = reinterpret_cast<Bytef *>(buf);
        zs.avail_out = uInt(sizeof(buf));
        ret = inflate(&zs, Z_NO_FLUSH);
        if (ret != Z_OK && ret != Z_STREAM_END) {
            inflateEnd(&zs);
            return fail(error, QStringLiteral("zlib 解压失败（错误码 %1）").arg(ret)), QByteArray();
        }
        out.append(buf, int(sizeof(buf) - zs.avail_out));
    } while (ret != Z_STREAM_END);

    inflateEnd(&zs);
    return out;
}

// ==================== [改动] 新增：PBF 各 message 解析 ====================
// 对应 osmformat.proto 中的 BlobHeader / Blob / StringTable / PrimitiveBlock 等。

// BlobHeader：type(1,string)、datasize(3,int32)
bool parseBlobHeader(const QByteArray &data, QString &type, qint32 &datasize, QString *error)
{
    Cursor c{data.constData(), int(data.size()), 0};
    while (!c.atEnd()) {
        int field = 0, wire = 0;
        if (!c.readTag(field, wire))
            return fail(error, QStringLiteral("BlobHeader 解析失败"));
        if (field == 1 && wire == 2) {
            const char *p = nullptr;
            int n = 0;
            if (!c.readBytes(p, n))
                return fail(error, QStringLiteral("BlobHeader.type 解析失败"));
            type = QString::fromUtf8(p, n);
        } else if (field == 3 && wire == 0) {
            quint64 v = 0;
            if (!c.readVarint(v))
                return fail(error, QStringLiteral("BlobHeader.datasize 解析失败"));
            datasize = qint32(v);
        } else if (!c.skip(wire)) {
            return fail(error, QStringLiteral("BlobHeader 未知字段解析失败"));
        }
    }
    if (type.isEmpty() || datasize <= 0)
        return fail(error, QStringLiteral("BlobHeader 缺少 type 或 datasize"));
    return true;
}

// Blob：raw(1)、raw_size(2)、zlib_data(3)、lzma(4)/bzip2(5)/lz4(6)/zstd(7)
bool parseBlob(const QByteArray &data, QByteArray &raw, QString *error)
{
    Cursor c{data.constData(), int(data.size()), 0};
    const char *rawData = nullptr;
    int rawLen = 0;
    const char *zlibData = nullptr;
    int zlibLen = 0;
    qint64 rawSize = -1;
    bool hasRaw = false;
    bool hasZlib = false;
    bool unsupported = false;

    while (!c.atEnd()) {
        int field = 0, wire = 0;
        if (!c.readTag(field, wire))
            return fail(error, QStringLiteral("Blob 解析失败"));
        if (field == 1 && wire == 2) {
            if (!c.readBytes(rawData, rawLen))
                return fail(error, QStringLiteral("Blob.raw 解析失败"));
            hasRaw = true;
        } else if (field == 2 && wire == 0) {
            quint64 v = 0;
            if (!c.readVarint(v))
                return fail(error, QStringLiteral("Blob.raw_size 解析失败"));
            rawSize = qint64(v);
        } else if (field == 3 && wire == 2) {
            if (!c.readBytes(zlibData, zlibLen))
                return fail(error, QStringLiteral("Blob.zlib_data 解析失败"));
            hasZlib = true;
        } else if (field == 4 || field == 5 || field == 6 || field == 7) {
            unsupported = true; // lzma / bzip2 / lz4 / zstd
            if (!c.skip(wire))
                return fail(error, QStringLiteral("Blob 压缩字段解析失败"));
        } else if (!c.skip(wire)) {
            return fail(error, QStringLiteral("Blob 未知字段解析失败"));
        }
    }

    if (hasRaw) {
        raw = QByteArray(rawData, rawLen);
        return true;
    }
    if (hasZlib) {
        raw = zlibInflate(zlibData, zlibLen, rawSize, error);
        return !raw.isEmpty();
    }
    if (unsupported)
        return fail(error, QStringLiteral("不支持的 PBF 压缩格式（仅支持 raw / zlib）"));
    return fail(error, QStringLiteral("PBF Blob 缺少数据"));
}

// StringTable：s(1, repeated bytes)
bool parseStringTable(const char *data, int len, QVector<QString> &table, QString *error)
{
    Cursor c{data, len, 0};
    while (!c.atEnd()) {
        int field = 0, wire = 0;
        if (!c.readTag(field, wire))
            return fail(error, QStringLiteral("StringTable 解析失败"));
        if (field == 1 && wire == 2) {
            const char *p = nullptr;
            int n = 0;
            if (!c.readBytes(p, n))
                return fail(error, QStringLiteral("StringTable.s 解析失败"));
            table.append(QString::fromUtf8(p, n));
        } else if (!c.skip(wire)) {
            return fail(error, QStringLiteral("StringTable 未知字段解析失败"));
        }
    }
    return true;
}

// Node：id(1,sint64)、keys(2,packed uint32)、vals(3,packed uint32)、lat(8,sint64)、lon(9,sint64)
bool scaleTimestamp(qint64 value, qint64 granularity, qint64 &result)
{
    if (granularity <= 0 || value > std::numeric_limits<qint64>::max() / granularity
        || value < std::numeric_limits<qint64>::min() / granularity) return false;
    result = value * granularity;
    return result != kUnknownTimestamp;
}

// Info.timestamp is int64; DenseInfo.timestamp is delta-coded sint64.
bool parseInfo(const char *data, int len, qint64 granularity, qint64 &timestamp)
{
    Cursor c{data, len, 0};
    while (!c.atEnd()) {
        int field = 0, wire = 0;
        if (!c.readTag(field, wire)) return false;
        if (field == 2 && wire == 0) {
            quint64 value = 0;
            if (!c.readVarint(value) || !scaleTimestamp(qint64(value), granularity, timestamp)) return false;
        } else if (!c.skip(wire)) return false;
    }
    return true;
}

bool parseDenseInfo(const char *data, int len, QVector<qint64> &deltas)
{
    Cursor c{data, len, 0};
    while (!c.atEnd()) {
        int field = 0, wire = 0;
        if (!c.readTag(field, wire)) return false;
        if (field == 2 && wire == 2) {
            const char *p = nullptr; int n = 0;
            if (!c.readBytes(p, n)) return false;
            Cursor packed{p, n, 0};
            while (!packed.atEnd()) {
                quint64 value = 0;
                if (!packed.readVarint(value)) return false;
                deltas.append(zigzagDecode(value));
            }
        } else if (field == 2 && wire == 0) {
            quint64 value = 0;
            if (!c.readVarint(value)) return false;
            deltas.append(zigzagDecode(value));
        } else if (!c.skip(wire)) return false;
    }
    return true;
}

bool parseNode(const char *data, int len, const QVector<QString> &st,
               qint64 granularity, qint64 latOffset, qint64 lonOffset, qint64 dateGranularity, OsmData &out)
{
    Cursor c{data, len, 0};
    Node node;
    QVector<quint64> keys, vals;

    while (!c.atEnd()) {
        int field = 0, wire = 0;
        if (!c.readTag(field, wire))
            return false;
        if (field == 1 && wire == 0) {
            quint64 v = 0;
            if (!c.readVarint(v)) return false;
            node.id = zigzagDecode(v);
        } else if (field == 2 && wire == 2) {
            const char *p = nullptr; int n = 0;
            if (!c.readBytes(p, n)) return false;
            parsePackedVarints(p, n, keys);
        } else if (field == 3 && wire == 2) {
            const char *p = nullptr; int n = 0;
            if (!c.readBytes(p, n)) return false;
            parsePackedVarints(p, n, vals);
        } else if (field == 4 && wire == 2) {
            const char *p = nullptr; int n = 0;
            if (!c.readBytes(p, n) || !parseInfo(p, n, dateGranularity, node.timestampMs)) return false;
        } else if (field == 8 && wire == 0) {
            quint64 v = 0;
            if (!c.readVarint(v)) return false;
            node.lat = double(latOffset + granularity * zigzagDecode(v)) / 1e9;
        } else if (field == 9 && wire == 0) {
            quint64 v = 0;
            if (!c.readVarint(v)) return false;
            node.lon = double(lonOffset + granularity * zigzagDecode(v)) / 1e9;
        } else if (!c.skip(wire)) {
            return false;
        }
    }

    const int tagCount = qMin(keys.size(), vals.size());
    node.tags.reserve(tagCount);
    for (int i = 0; i < tagCount; ++i) {
        if (keys[i] < quint64(st.size()) && vals[i] < quint64(st.size()))
            node.tags.append(Tag{st[int(keys[i])], st[int(vals[i])]});
    }
    out.addNode(std::move(node));
    return true;
}

// DenseNodes：id(1)/lat(8)/lon(9) 均为 packed sint64（delta），keys_vals(10) 为 packed int32（delta，0 分隔节点）
bool parseDenseNodes(const char *data, int len, const QVector<QString> &st,
                     qint64 granularity, qint64 latOffset, qint64 lonOffset, qint64 dateGranularity, OsmData &out)
{
    Cursor c{data, len, 0};
    QVector<qint64> ids, lats, lons;
    QVector<qint64> timestamps;
    QVector<qint32> keysVals;

    while (!c.atEnd()) {
        int field = 0, wire = 0;
        if (!c.readTag(field, wire))
            return false;
        if (field == 1 && wire == 2) {
            const char *p = nullptr; int n = 0;
            if (!c.readBytes(p, n)) return false;
            parsePackedSint64(p, n, ids);
        } else if (field == 5 && wire == 2) {
            const char *p = nullptr; int n = 0;
            if (!c.readBytes(p, n) || !parseDenseInfo(p, n, timestamps)) return false;
        } else if (field == 8 && wire == 2) {
            const char *p = nullptr; int n = 0;
            if (!c.readBytes(p, n)) return false;
            parsePackedSint64(p, n, lats);
        } else if (field == 9 && wire == 2) {
            const char *p = nullptr; int n = 0;
            if (!c.readBytes(p, n)) return false;
            parsePackedSint64(p, n, lons);
        } else if (field == 10 && wire == 2) {
            const char *p = nullptr; int n = 0;
            if (!c.readBytes(p, n)) return false;
            Cursor kc{p, n, 0};
            quint64 v = 0;
            while (kc.readVarint(v))
                keysVals.append(qint32(v));
        } else if (!c.skip(wire)) {
            return false;
        }
    }

    if (ids.size() != lats.size() || ids.size() != lons.size()) return false;
    if (!timestamps.isEmpty() && timestamps.size() != ids.size()) return false;
    qint64 timestamp = 0;
    qint64 id = 0, lat = 0, lon = 0;
    const auto *idDeltas = ids.constData();
    const auto *latDeltas = lats.constData();
    const auto *lonDeltas = lons.constData();
    int kvIdx = 0;
    for (int i = 0; i < ids.size(); ++i) {
        id += idDeltas[i]; lat += latDeltas[i]; lon += lonDeltas[i];
        Node node;
        node.id = id;
        if (!timestamps.isEmpty()) {
            const qint64 delta = timestamps[i];
            if ((delta > 0 && timestamp > std::numeric_limits<qint64>::max() - delta)
                || (delta < 0 && timestamp < std::numeric_limits<qint64>::min() - delta)) return false;
            timestamp += delta;
            if (!scaleTimestamp(timestamp, dateGranularity, node.timestampMs)) return false;
        }
        node.lat = double(latOffset + granularity * lat) / 1e9;
        node.lon = double(lonOffset + granularity * lon) / 1e9;

        while (kvIdx < keysVals.size() && keysVals[kvIdx] != 0) {
            const quint32 k = quint32(keysVals[kvIdx++]);
            const quint32 v = (kvIdx < keysVals.size() && keysVals[kvIdx] != 0)
                                  ? quint32(keysVals[kvIdx++])
                                  : 0;
            if (k < quint32(st.size()) && v < quint32(st.size()))
                node.tags.append(Tag{st[int(k)], st[int(v)]});
        }
        if (kvIdx < keysVals.size())
            ++kvIdx; // 跳过节点分隔符 0

        out.addNode(std::move(node));
    }
    return true;
}

// Way：id(1,int64)、keys(2)、vals(3)、refs(8, packed sint64 delta)
bool parseWay(const char *data, int len, const QVector<QString> &st, qint64 dateGranularity, OsmData &out)
{
    Cursor c{data, len, 0};
    Way way;
    QVector<quint64> keys, vals;
    QVector<qint64> refs;

    while (!c.atEnd()) {
        int field = 0, wire = 0;
        if (!c.readTag(field, wire))
            return false;
        if (field == 1 && wire == 0) {
            quint64 v = 0;
            if (!c.readVarint(v)) return false;
            way.id = qint64(v);
        } else if (field == 2 && wire == 2) {
            const char *p = nullptr; int n = 0;
            if (!c.readBytes(p, n)) return false;
            parsePackedVarints(p, n, keys);
        } else if (field == 3 && wire == 2) {
            const char *p = nullptr; int n = 0;
            if (!c.readBytes(p, n)) return false;
            parsePackedVarints(p, n, vals);
        } else if (field == 4 && wire == 2) {
            const char *p = nullptr; int n = 0;
            if (!c.readBytes(p, n) || !parseInfo(p, n, dateGranularity, way.timestampMs)) return false;
        } else if (field == 8 && wire == 2) {
            const char *p = nullptr; int n = 0;
            if (!c.readBytes(p, n)) return false;
            parsePackedSint64(p, n, refs);
        } else if (!c.skip(wire)) {
            return false;
        }
    }

    const int tagCount = qMin(keys.size(), vals.size());
    way.tags.reserve(tagCount);
    for (int i = 0; i < tagCount; ++i) {
        if (keys[i] < quint64(st.size()) && vals[i] < quint64(st.size()))
            way.tags.append(Tag{st[int(keys[i])], st[int(vals[i])]});
    }
    qint64 ref = 0;
    for (auto &delta : refs) { ref += delta; delta = ref; }
    way.nodeIds = std::move(refs);
    out.addWay(std::move(way));
    return true;
}

// Relation：id(1,int64)、keys(2)、vals(3)、roles_sid(8,packed int32)、memids(9,packed sint64 delta)、types(10,packed enum)
bool parseRelation(const char *data, int len, const QVector<QString> &st, qint64 dateGranularity, OsmData &out)
{
    Cursor c{data, len, 0};
    Relation rel;
    QVector<quint64> keys, vals;
    QVector<qint32> rolesSid, types;
    QVector<qint64> memids;

    while (!c.atEnd()) {
        int field = 0, wire = 0;
        if (!c.readTag(field, wire))
            return false;
        if (field == 1 && wire == 0) {
            quint64 v = 0;
            if (!c.readVarint(v)) return false;
            rel.id = qint64(v);
        } else if (field == 2 && wire == 2) {
            const char *p = nullptr; int n = 0;
            if (!c.readBytes(p, n)) return false;
            parsePackedVarints(p, n, keys);
        } else if (field == 3 && wire == 2) {
            const char *p = nullptr; int n = 0;
            if (!c.readBytes(p, n)) return false;
            parsePackedVarints(p, n, vals);
        } else if (field == 4 && wire == 2) {
            const char *p = nullptr; int n = 0;
            if (!c.readBytes(p, n) || !parseInfo(p, n, dateGranularity, rel.timestampMs)) return false;
        } else if (field == 8 && wire == 2) {
            const char *p = nullptr; int n = 0;
            if (!c.readBytes(p, n)) return false;
            Cursor rc{p, n, 0};
            quint64 v = 0;
            while (rc.readVarint(v))
                rolesSid.append(qint32(v));
        } else if (field == 9 && wire == 2) {
            const char *p = nullptr; int n = 0;
            if (!c.readBytes(p, n)) return false;
            parsePackedSint64(p, n, memids);
        } else if (field == 10 && wire == 2) {
            const char *p = nullptr; int n = 0;
            if (!c.readBytes(p, n)) return false;
            Cursor tc{p, n, 0};
            quint64 v = 0;
            while (tc.readVarint(v))
                types.append(qint32(v));
        } else if (!c.skip(wire)) {
            return false;
        }
    }

    const int tagCount = qMin(keys.size(), vals.size());
    rel.tags.reserve(tagCount);
    for (int i = 0; i < tagCount; ++i) {
        if (keys[i] < quint64(st.size()) && vals[i] < quint64(st.size()))
            rel.tags.append(Tag{st[int(keys[i])], st[int(vals[i])]});
    }

    qint64 mid = 0;
    const int memberCount = qMin(qMin(memids.size(), rolesSid.size()), types.size());
    rel.members.reserve(memberCount);
    for (int i = 0; i < memberCount; ++i) {
        RelationMember m;
        switch (types[i]) {
        case 1: m.type = RelationMember::Type::Way; break;
        case 2: m.type = RelationMember::Type::Relation; break;
        default: m.type = RelationMember::Type::Node; break;
        }
        mid += memids[i];
        m.ref = mid;
        if (rolesSid[i] >= 0 && rolesSid[i] < st.size())
            m.role = st[rolesSid[i]];
        rel.members.append(m);
    }
    out.addRelation(std::move(rel));
    return true;
}

// PrimitiveGroup：nodes(1)、dense(2)、ways(3)、relations(4)
bool parsePrimitiveGroup(const char *data, int len, const QVector<QString> &st,
                         qint64 granularity, qint64 latOffset, qint64 lonOffset,
                         qint64 dateGranularity, OsmData &out, QString *error)
{
    Cursor c{data, len, 0};
    while (!c.atEnd()) {
        int field = 0, wire = 0;
        if (!c.readTag(field, wire))
            return fail(error, QStringLiteral("PrimitiveGroup 解析失败"));
        if (field == 1 && wire == 2) {
            const char *p = nullptr; int n = 0;
            if (!c.readBytes(p, n)) return false;
            if (!parseNode(p, n, st, granularity, latOffset, lonOffset, dateGranularity, out))
                return fail(error, QStringLiteral("Node 解析失败"));
        } else if (field == 2 && wire == 2) {
            const char *p = nullptr; int n = 0;
            if (!c.readBytes(p, n)) return false;
            if (!parseDenseNodes(p, n, st, granularity, latOffset, lonOffset, dateGranularity, out))
                return fail(error, QStringLiteral("DenseNodes 解析失败"));
        } else if (field == 3 && wire == 2) {
            const char *p = nullptr; int n = 0;
            if (!c.readBytes(p, n)) return false;
            if (!parseWay(p, n, st, dateGranularity, out))
                return fail(error, QStringLiteral("Way 解析失败"));
        } else if (field == 4 && wire == 2) {
            const char *p = nullptr; int n = 0;
            if (!c.readBytes(p, n)) return false;
            if (!parseRelation(p, n, st, dateGranularity, out))
                return fail(error, QStringLiteral("Relation 解析失败"));
        } else if (!c.skip(wire)) {
            return fail(error, QStringLiteral("PrimitiveGroup 未知字段解析失败"));
        }
    }
    return true;
}

// PrimitiveBlock：stringtable(1)、primitivegroup(2, repeated)、granularity(17)、date_granularity(18)、lat_offset(19)、lon_offset(20)
bool parsePrimitiveBlock(const QByteArray &data, OsmData &out, QString *error)
{
    Cursor c{data.constData(), int(data.size()), 0};
    QVector<QString> stringTable;
    QVector<QByteArrayView> groups;
    qint64 granularity = 100;
    qint64 dateGranularity = 1000;
    qint64 latOffset = 0;
    qint64 lonOffset = 0;

    while (!c.atEnd()) {
        int field = 0, wire = 0;
        if (!c.readTag(field, wire))
            return fail(error, QStringLiteral("PrimitiveBlock 解析失败"));
        if (field == 1 && wire == 2) {
            const char *p = nullptr; int n = 0;
            if (!c.readBytes(p, n))
                return fail(error, QStringLiteral("PrimitiveBlock.stringtable 解析失败"));
            if (!parseStringTable(p, n, stringTable, error))
                return false;
        } else if (field == 2 && wire == 2) {
            const char *p = nullptr; int n = 0;
            if (!c.readBytes(p, n))
                return fail(error, QStringLiteral("PrimitiveBlock.primitivegroup 解析失败"));
            groups.append(QByteArrayView(p, n));
        } else if (field == 17 && wire == 0) {
            quint64 v = 0;
            if (!c.readVarint(v)) return false;
            granularity = qint64(v);
        } else if (field == 18 && wire == 0) {
            quint64 v = 0;
            if (!c.readVarint(v)) return false;
            if (v == 0 || v > quint64(std::numeric_limits<qint32>::max()))
                return fail(error, QStringLiteral("时间粒度无效"));
            dateGranularity = qint64(v);
        } else if (field == 19 && wire == 0) {
            quint64 v = 0;
            if (!c.readVarint(v)) return false;
            latOffset = qint64(v);
        } else if (field == 20 && wire == 0) {
            quint64 v = 0;
            if (!c.readVarint(v)) return false;
            lonOffset = qint64(v);
        } else if (!c.skip(wire)) {
            return fail(error, QStringLiteral("PrimitiveBlock 未知字段解析失败"));
        }
    }

    for (QByteArrayView g : groups) {
        if (!parsePrimitiveGroup(g.data(), int(g.size()), stringTable,
                                 granularity, latOffset, lonOffset, dateGranularity, out, error))
            return false;
    }
    return true;
}

} // namespace

// ==================== [改动] 新增：PbfOsmParser::parse 主流程 ====================
// 文件结构：循环读取 [4 字节大端长度][BlobHeader][Blob]，Blob 解压后按类型分发处理。
bool PbfOsmParser::parse(QIODevice &in, OsmData &out, QString *error,
                         std::function<void(double)> progress, std::atomic_bool *cancel)
{
    out.clear();
    const qint64 total = in.size();

    while (true) {
        if (cancel && cancel->load(std::memory_order_relaxed))
            return fail(error, QStringLiteral("解析已取消"));

        // 读取 4 字节大端（网络字节序）的 BlobHeader 长度
        char lenBuf[4];
        const qint64 got = in.read(lenBuf, 4);
        if (got == 0)
            break; // 正常结束
        if (got != 4)
            return fail(error, QStringLiteral("PBF 文件头不完整"));

        const quint32 headerLen = (quint32(quint8(lenBuf[0])) << 24)
                                | (quint32(quint8(lenBuf[1])) << 16)
                                | (quint32(quint8(lenBuf[2])) << 8)
                                | quint32(quint8(lenBuf[3]));
        if (headerLen == 0 || headerLen > (64u * 1024u * 1024u))
            return fail(error, QStringLiteral("PBF BlobHeader 长度非法"));

        const QByteArray headerData = in.read(qint64(headerLen));
        if (headerData.size() != qint64(headerLen))
            return fail(error, QStringLiteral("PBF BlobHeader 数据不完整"));

        QString type;
        qint32 dataSize = 0;
        if (!parseBlobHeader(headerData, type, dataSize, error))
            return false;

        const QByteArray blobData = in.read(qint64(dataSize));
        if (blobData.size() != dataSize)
            return fail(error, QStringLiteral("PBF Blob 数据不完整"));

        QByteArray raw;
        if (!parseBlob(blobData, raw, error))
            return false;

        if (type == QLatin1String("OSMHeader")) {
            // HeaderBlock：包含 bbox/版本等元信息，当前解析器忽略，直接跳过
        } else if (type == QLatin1String("OSMData")) {
            if (!parsePrimitiveBlock(raw, out, error))
                return false;
        }
        // 其他未知类型的 block 直接忽略

        if (progress && total > 0) {
            const double p = double(in.pos()) / double(total);
            progress(p);
        }
    }

    // HeaderBlock 里的 bbox 被跳过，所以 PBF 的范围只能由解析过程中累计的
    // 节点经纬度极值给出（见 OsmData::nodeExtent）——没有这一步，PBF 解析完
    // 的 bounds 恒为无效，画布上就没有经纬度网格可画。
    out.finalizeBounds();
    if (progress && total > 0)
        progress(1.0);
    return true;
}

} // namespace osm
