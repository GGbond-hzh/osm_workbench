// ============================================================================
// io/format/navreader.cpp —— .osmnav 读取与索引校验实现
// 所属：src/core/io/format（osm_core 静态库）
// 说明：读取器以文件头中的段范围作为信任边界；每条记录先验证 u32 长度、记录
//       幻数、版本和枚举，再解码 QDataStream 字段。这样损坏的文件不会只读到
//       一半还被当成“成功”。
// ============================================================================

#include "io/format/navreader.h"
#include "io/format/navformat.h"
#include "io/format/navwire.h"

#include <QDataStream>
#include <QIODevice>
#include <QSet>

#include <algorithm>
#include <cmath>
#include <limits>

namespace osm::nav {

namespace {

bool fail(QString *error, const QString &message)
{
    if (error)
        *error = message;
    return false;
}

bool cancelled(std::atomic_bool *cancel)
{
    return cancel && cancel->load(std::memory_order_relaxed);
}

bool validCoordinate(double lon, double lat)
{
    return std::isfinite(lon) && std::isfinite(lat)
        && lon >= -180.0 && lon <= 180.0 && lat >= -90.0 && lat <= 90.0;
}

bool rangeInside(quint64 offset, quint64 length, quint64 sectionOffset,
                 quint64 sectionLength)
{
    if (offset < sectionOffset || sectionLength < 4)
        return false;
    const quint64 relative = offset - sectionOffset;
    return relative <= sectionLength
        && quint64(4) + length <= sectionLength - relative;
}

bool readPayload(QIODevice &in, const NavFileInfo &info,
                 const NavIdIndexEntry &entry, QByteArray &payload,
                 QString *error)
{
    if (entry.recordLength == 0)
        return fail(error, QStringLiteral("记录长度为零"));
    if (quint64(entry.recordLength) > quint64(std::numeric_limits<int>::max()))
        return fail(error, QStringLiteral("记录过大，超出当前进程可读范围"));
    const quint64 payloadEnd = entry.recordOffset + quint64(4) + entry.recordLength;
    if (payloadEnd > info.fileSize || payloadEnd < entry.recordOffset)
        return fail(error, QStringLiteral("记录范围越过文件末尾"));
    if (!in.seek(qint64(entry.recordOffset)))
        return fail(error, QStringLiteral("无法定位记录偏移"));

    QDataStream stream(&in);
    wire::configureStream(stream);
    quint32 storedLength = 0;
    stream >> storedLength;
    if (stream.status() != QDataStream::Ok)
        return fail(error, QStringLiteral("记录长度读取失败"));
    if (storedLength != entry.recordLength)
        return fail(error, QStringLiteral("记录长度与索引不一致"));
    payload.resize(int(storedLength));
    if (storedLength > 0 && in.read(payload.data(), payload.size()) != payload.size())
        return fail(error, QStringLiteral("记录内容被截断"));
    return true;
}

bool decodeRoad(const QByteArray &payload, const NavIdIndexEntry &entry,
                NavRoad &out, QString *error)
{
    QDataStream stream(payload);
    wire::configureStream(stream);
    quint32 magic = 0;
    quint16 version = 0;
    quint16 reserved = 0;
    quint8 roadClass = 0;
    quint8 direction = 0;
    quint16 reserved16 = 0;
    quint32 pointCount = 0;
    NavRoad road;
    stream >> magic >> version >> reserved
           >> road.sourceWayId
           >> road.timestampMs
           >> roadClass
           >> direction
           >> road.flags
           >> road.speedLimitKph
           >> reserved16
           >> pointCount;
    if (stream.status() != QDataStream::Ok)
        return fail(error, QStringLiteral("路网记录头读取失败"));
    if (magic != kRoadRecordMagic)
        return fail(error, QStringLiteral("记录类型不是路网"));
    if (version != kRecordVersion)
        return fail(error, QStringLiteral("不支持的路网记录版本: %1").arg(version));
    if (road.sourceWayId != entry.sourceId)
        return fail(error, QStringLiteral("路网记录 ID 与索引不一致"));
    if (direction > quint8(NavRoadDirection::Backward))
        return fail(error, QStringLiteral("路网方向枚举无效: %1").arg(direction));
    if (!wire::readString(stream, road.name, error, 4u * 1024u * 1024u)
        || !wire::readString(stream, road.ref, error, 1024u * 1024u)
        || !wire::readString(stream, road.highway, error, 1024u * 1024u)) {
        return false;
    }
    if (pointCount < 2 || pointCount > quint32(std::numeric_limits<int>::max()))
        return fail(error, QStringLiteral("路网点数无效: %1").arg(pointCount));
    road.roadClass = static_cast<NavRoadClass>(roadClass);
    road.direction = static_cast<NavRoadDirection>(direction);
    road.points.reserve(int(pointCount));
    for (quint32 i = 0; i < pointCount; ++i) {
        NavPoint point;
        stream >> point.nodeId >> point.lon >> point.lat;
        if (stream.status() != QDataStream::Ok)
            return fail(error, QStringLiteral("路网点 %1 读取失败").arg(i));
        if (point.nodeId == 0 || !validCoordinate(point.lon, point.lat))
            return fail(error, QStringLiteral("路网点 %1 的 ID 或坐标无效").arg(i));
        road.points.append(point);
    }
    if (stream.status() != QDataStream::Ok || !stream.atEnd())
        return fail(error, QStringLiteral("路网记录长度与内容不一致"));
    out = std::move(road);
    return true;
}

bool decodePoi(const QByteArray &payload, const NavIdIndexEntry &entry,
               NavPoi &out, QString *error)
{
    QDataStream stream(payload);
    wire::configureStream(stream);
    quint32 magic = 0;
    quint16 version = 0;
    quint16 reserved = 0;
    quint8 category = 0;
    quint8 reserved8 = 0;
    quint16 reserved16 = 0;
    NavPoi poi;
    stream >> magic >> version >> reserved
           >> poi.sourceNodeId
           >> poi.timestampMs
           >> category
           >> reserved8
           >> reserved16
           >> poi.lon
           >> poi.lat;
    if (stream.status() != QDataStream::Ok)
        return fail(error, QStringLiteral("POI 记录头读取失败"));
    if (magic != kPoiRecordMagic)
        return fail(error, QStringLiteral("记录类型不是 POI"));
    if (version != kRecordVersion)
        return fail(error, QStringLiteral("不支持的 POI 记录版本: %1").arg(version));
    if (poi.sourceNodeId != entry.sourceId)
        return fail(error, QStringLiteral("POI 记录 ID 与索引不一致"));
    if (!wire::readString(stream, poi.name, error, 4u * 1024u * 1024u)
        || !wire::readString(stream, poi.categoryValue, error, 1024u * 1024u)
        || !wire::readString(stream, poi.address, error, 4u * 1024u * 1024u)) {
        return false;
    }
    if (!validCoordinate(poi.lon, poi.lat))
        return fail(error, QStringLiteral("POI 坐标无效"));
    if (stream.status() != QDataStream::Ok || !stream.atEnd())
        return fail(error, QStringLiteral("POI 记录长度与内容不一致"));
    poi.category = static_cast<NavPoiCategory>(category);
    out = std::move(poi);
    return true;
}

bool recordBelongsToSection(const NavIdIndexEntry &entry, const NavFileInfo &info)
{
    return entry.kind == NavElementKind::Road
        ? rangeInside(entry.recordOffset, entry.recordLength,
                      info.roadSectionOffset, info.roadSectionLength)
        : rangeInside(entry.recordOffset, entry.recordLength,
                      info.poiSectionOffset, info.poiSectionLength);
}

} // namespace

bool NavReader::readFileInfo(QIODevice &in, NavFileInfo &info, QString *error)
{
    NavFileInfo parsed;
    if (!wire::readHeader(in, parsed, error))
        return false;
    if (!wire::readMetadata(in, parsed, error))
        return false;
    info = std::move(parsed);
    return true;
}

bool NavReader::readIndex(QIODevice &in, const NavFileInfo &info, NavIndex &index,
                          QString *error)
{
    if (info.idIndexCount > quint64(std::numeric_limits<int>::max()) / 32)
        return fail(error, QStringLiteral("ID 索引条目数超出当前进程范围"));
    const quint64 expectedIdBytes = info.idIndexCount * 32u;
    if (info.idIndexLength != expectedIdBytes)
        return fail(error, QStringLiteral("ID 索引段长度与条目数不一致"));
    if (!in.seek(qint64(info.idIndexOffset)))
        return fail(error, QStringLiteral("无法定位 ID 索引段"));
    QByteArray idBytes;
    idBytes.resize(int(expectedIdBytes));
    if (expectedIdBytes > 0 && in.read(idBytes.data(), idBytes.size()) != idBytes.size())
        return fail(error, QStringLiteral("ID 索引段被截断"));

    NavIndex parsed;
    parsed.ids.reserve(int(info.idIndexCount));
    QDataStream idStream(idBytes);
    wire::configureStream(idStream);
    for (quint64 i = 0; i < info.idIndexCount; ++i) {
        quint8 kind = 0;
        quint8 reserved8 = 0;
        quint16 reserved16 = 0;
        quint32 reserved32 = 0;
        NavIdIndexEntry entry;
        idStream >> kind
                 >> reserved8
                 >> reserved16
                 >> entry.sourceId
                 >> entry.recordOffset
                 >> entry.recordLength
                 >> entry.recordOrdinal
                 >> reserved32;
        if (idStream.status() != QDataStream::Ok)
            return fail(error, QStringLiteral("ID 索引第 %1 条读取失败").arg(i));
        if (kind != quint8(NavElementKind::Road) && kind != quint8(NavElementKind::Poi))
            return fail(error, QStringLiteral("ID 索引第 %1 条类型无效").arg(i));
        entry.kind = static_cast<NavElementKind>(kind);
        if (entry.sourceId == 0 || entry.recordLength == 0
            || !recordBelongsToSection(entry, info)) {
            return fail(error, QStringLiteral("ID 索引第 %1 条范围或 ID 无效").arg(i));
        }
        if (entry.kind == NavElementKind::Road) {
            if (parsed.roadsById.contains(entry.sourceId)
                || entry.recordOrdinal >= info.roadCount) {
                return fail(error, QStringLiteral("路网 ID 索引重复或序号越界: %1")
                                       .arg(entry.sourceId));
            }
            parsed.roadsById.insert(entry.sourceId, entry);
        } else {
            if (parsed.poisById.contains(entry.sourceId)
                || entry.recordOrdinal >= info.poiCount) {
                return fail(error, QStringLiteral("POI ID 索引重复或序号越界: %1")
                                       .arg(entry.sourceId));
            }
            parsed.poisById.insert(entry.sourceId, entry);
        }
        parsed.ids.append(entry);
    }
    if (idStream.status() != QDataStream::Ok || !idStream.atEnd())
        return fail(error, QStringLiteral("ID 索引段长度与内容不一致"));
    if (quint64(parsed.roadsById.size()) != info.roadCount
        || quint64(parsed.poisById.size()) != info.poiCount) {
        return fail(error, QStringLiteral("ID 索引未覆盖文件头声明的全部要素"));
    }

    if (info.nameIndexCount > quint64(std::numeric_limits<int>::max()))
        return fail(error, QStringLiteral("名称索引条目数超出当前进程范围"));
    if (info.nameIndexLength > quint64(std::numeric_limits<int>::max()))
        return fail(error, QStringLiteral("名称索引段超出当前进程可读范围"));
    if (!in.seek(qint64(info.nameIndexOffset)))
        return fail(error, QStringLiteral("无法定位名称索引段"));
    QByteArray nameBytes;
    nameBytes.resize(int(info.nameIndexLength));
    if (info.nameIndexLength > 0
        && in.read(nameBytes.data(), nameBytes.size()) != nameBytes.size()) {
        return fail(error, QStringLiteral("名称索引段被截断"));
    }
    QDataStream nameStream(nameBytes);
    wire::configureStream(nameStream);
    for (quint64 i = 0; i < info.nameIndexCount; ++i) {
        QString name;
        quint32 refCount = 0;
        if (!wire::readString(nameStream, name, error, 4u * 1024u * 1024u))
            return false;
        nameStream >> refCount;
        if (nameStream.status() != QDataStream::Ok)
            return fail(error, QStringLiteral("名称索引第 %1 条读取失败").arg(i));
        if (name.isEmpty() || name != normalizeNavName(name))
            return fail(error, QStringLiteral("名称索引第 %1 条未规范化").arg(i));
        if (parsed.names.contains(name))
            return fail(error, QStringLiteral("名称索引重复: %1").arg(name));
        QVector<NavNameRef> refs;
        refs.reserve(int(std::min<quint32>(refCount, 1000000u)));
        for (quint32 r = 0; r < refCount; ++r) {
            quint8 kind = 0;
            quint8 reserved8 = 0;
            quint16 reserved16 = 0;
            quint32 reserved32 = 0;
            NavNameRef ref;
            nameStream >> kind
                       >> reserved8
                       >> reserved16
                       >> ref.sourceId
                       >> ref.recordOrdinal
                       >> reserved32;
            if (nameStream.status() != QDataStream::Ok)
                return fail(error, QStringLiteral("名称索引引用读取失败"));
            if (kind != quint8(NavElementKind::Road)
                && kind != quint8(NavElementKind::Poi)) {
                return fail(error, QStringLiteral("名称索引引用类型无效"));
            }
            ref.kind = static_cast<NavElementKind>(kind);
            const NavIdIndexEntry *entry = ref.kind == NavElementKind::Road
                ? parsed.findRoad(ref.sourceId) : parsed.findPoi(ref.sourceId);
            if (!entry || entry->recordOrdinal != ref.recordOrdinal)
                return fail(error, QStringLiteral("名称索引引用不存在的要素"));
            refs.append(ref);
        }
        parsed.names.insert(name, std::move(refs));
    }
    if (nameStream.status() != QDataStream::Ok || !nameStream.atEnd())
        return fail(error, QStringLiteral("名称索引段长度与内容不一致"));

    index = std::move(parsed);
    return true;
}

bool NavReader::readRoadAt(QIODevice &in, const NavFileInfo &info,
                           const NavIdIndexEntry &entry, NavRoad &out,
                           QString *error)
{
    if (entry.kind != NavElementKind::Road
        || !rangeInside(entry.recordOffset, entry.recordLength,
                        info.roadSectionOffset, info.roadSectionLength)) {
        return fail(error, QStringLiteral("索引不是有效的路网记录"));
    }
    QByteArray payload;
    if (!readPayload(in, info, entry, payload, error))
        return false;
    return decodeRoad(payload, entry, out, error);
}

bool NavReader::readPoiAt(QIODevice &in, const NavFileInfo &info,
                          const NavIdIndexEntry &entry, NavPoi &out,
                          QString *error)
{
    if (entry.kind != NavElementKind::Poi
        || !rangeInside(entry.recordOffset, entry.recordLength,
                        info.poiSectionOffset, info.poiSectionLength)) {
        return fail(error, QStringLiteral("索引不是有效的 POI 记录"));
    }
    QByteArray payload;
    if (!readPayload(in, info, entry, payload, error))
        return false;
    return decodePoi(payload, entry, out, error);
}

bool NavReader::readRoadById(QIODevice &in, const NavFileInfo &info,
                             const NavIndex &index, qint64 sourceWayId,
                             NavRoad &out, QString *error)
{
    const NavIdIndexEntry *entry = index.findRoad(sourceWayId);
    if (!entry)
        return fail(error, QStringLiteral("未找到源 way %1").arg(sourceWayId));
    return readRoadAt(in, info, *entry, out, error);
}

bool NavReader::readPoiById(QIODevice &in, const NavFileInfo &info,
                            const NavIndex &index, qint64 sourceNodeId,
                            NavPoi &out, QString *error)
{
    const NavIdIndexEntry *entry = index.findPoi(sourceNodeId);
    if (!entry)
        return fail(error, QStringLiteral("未找到源 node %1").arg(sourceNodeId));
    return readPoiAt(in, info, *entry, out, error);
}

bool NavReader::read(QIODevice &in, NavDataset &out, NavIndex *index,
                     QString *error, std::function<void(double)> progress,
                     std::atomic_bool *cancel)
{
    if (cancelled(cancel))
        return fail(error, QStringLiteral("读取已取消"));
    NavFileInfo info;
    NavIndex parsedIndex;
    if (!readFileInfo(in, info, error) || !readIndex(in, info, parsedIndex, error))
        return false;

    NavDataset result;
    result.info = info;
    result.roads.reserve(int(std::min<quint64>(info.roadCount,
                                              quint64(std::numeric_limits<int>::max()))));
    result.pois.reserve(int(std::min<quint64>(info.poiCount,
                                             quint64(std::numeric_limits<int>::max()))));

    const qint64 total = qint64(parsedIndex.ids.size());
    qint64 done = 0;
    for (const NavIdIndexEntry &entry : parsedIndex.ids) {
        if (cancelled(cancel))
            return fail(error, QStringLiteral("读取已取消"));
        if (entry.kind == NavElementKind::Road) {
            NavRoad road;
            if (!readRoadAt(in, info, entry, road, error))
                return false;
            result.roads.append(std::move(road));
        } else {
            NavPoi poi;
            if (!readPoiAt(in, info, entry, poi, error))
                return false;
            result.pois.append(std::move(poi));
        }
        ++done;
        if (progress && total > 0 && (done % 1000 == 0 || done == total))
            progress(double(done) / double(total));
    }
    if (quint64(result.roads.size()) != info.roadCount
        || quint64(result.pois.size()) != info.poiCount) {
        return fail(error, QStringLiteral("读取要素数量与文件头不一致"));
    }
    if (progress)
        progress(1.0);
    out = std::move(result);
    if (index)
        *index = std::move(parsedIndex);
    if (error)
        error->clear();
    return true;
}

} // namespace osm::nav
