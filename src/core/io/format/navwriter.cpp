// ============================================================================
// io/format/navwriter.cpp —— .osmnav 写出实现
// 所属：src/core/io/format（osm_core 静态库）
//
// 写入顺序：256B 头占位 → 元数据 → 路网记录 → POI 记录 → ID 索引 →
//           名称倒排索引 → 回填文件头。
// 记录偏移由写入时实际位置得到，不使用估算值；这保证了按 ID 随机定位在
// 任何大文件上都成立。所有单条记录先序列化到临时 QByteArray，以便在记录
// 前写 u32 长度并让读取端能够安全跳过损坏/未知扩展记录。
// ============================================================================

#include "io/format/navwriter.h"
#include "io/format/navformat.h"
#include "io/format/navwire.h"

#include <QBuffer>
#include <QDataStream>
#include <QDateTime>
#include <QIODevice>
#include <QMap>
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

bool validCoordinate(double lon, double lat)
{
    return std::isfinite(lon) && std::isfinite(lat)
        && lon >= -180.0 && lon <= 180.0 && lat >= -90.0 && lat <= 90.0;
}

bool cancelled(std::atomic_bool *cancel)
{
    return cancel && cancel->load(std::memory_order_relaxed);
}

QByteArray serializeRoad(const NavRoad &road, QString *error)
{
    QByteArray payload;
    QBuffer buffer(&payload);
    if (!buffer.open(QIODevice::WriteOnly))
        return {};
    QDataStream stream(&buffer);
    wire::configureStream(stream);
    stream << kRoadRecordMagic
           << quint16(kRecordVersion)
           << quint16(0)
           << road.sourceWayId
           << road.timestampMs
           << quint8(road.roadClass)
           << quint8(road.direction)
           << road.flags
           << road.speedLimitKph
           << quint16(0)
           << quint32(road.points.size());
    if (!wire::writeString(stream, road.name, error)
        || !wire::writeString(stream, road.ref, error)
        || !wire::writeString(stream, road.highway, error)) {
        return {};
    }
    for (const NavPoint &point : road.points)
        stream << point.nodeId << point.lon << point.lat;
    if (stream.status() != QDataStream::Ok) {
        fail(error, QStringLiteral("路网记录序列化失败（way %1）").arg(road.sourceWayId));
        return {};
    }
    return payload;
}

QByteArray serializePoi(const NavPoi &poi, QString *error)
{
    QByteArray payload;
    QBuffer buffer(&payload);
    if (!buffer.open(QIODevice::WriteOnly))
        return {};
    QDataStream stream(&buffer);
    wire::configureStream(stream);
    stream << kPoiRecordMagic
           << quint16(kRecordVersion)
           << quint16(0)
           << poi.sourceNodeId
           << poi.timestampMs
           << quint8(poi.category)
           << quint8(0)
           << quint16(0)
           << poi.lon
           << poi.lat;
    if (!wire::writeString(stream, poi.name, error)
        || !wire::writeString(stream, poi.categoryValue, error)
        || !wire::writeString(stream, poi.address, error)) {
        return {};
    }
    if (stream.status() != QDataStream::Ok) {
        fail(error, QStringLiteral("POI 记录序列化失败（node %1）").arg(poi.sourceNodeId));
        return {};
    }
    return payload;
}

bool writeRecord(QIODevice &out, const QByteArray &payload, QString *error)
{
    if (quint64(payload.size()) > std::numeric_limits<quint32>::max())
        return fail(error, QStringLiteral("单条记录超过 4 GiB 格式上限"));
    QDataStream stream(&out);
    wire::configureStream(stream);
    stream << quint32(payload.size());
    if (!payload.isEmpty()
        && stream.writeRawData(payload.constData(), payload.size()) != payload.size()) {
        return fail(error, QStringLiteral("记录内容写入不完整"));
    }
    if (stream.status() != QDataStream::Ok)
        return fail(error, QStringLiteral("记录写入失败"));
    return true;
}

void addNameRef(QMap<QString, QVector<NavNameRef>> &names,
                const QString &name, const NavNameRef &ref)
{
    const QString normalized = normalizeNavName(name);
    if (normalized.isEmpty())
        return;
    QVector<NavNameRef> &refs = names[normalized];
    if (refs.isEmpty() || !(refs.last() == ref))
        refs.append(ref);
}

bool validateData(const NavDataset &data, QString *error)
{
    if (data.info.crsEpsg != kCrsWgs84 || data.info.axisOrder != kAxisOrderLonLat
        || data.info.projection != kProjectionNone) {
        return fail(error, QStringLiteral("v1 只允许写出 EPSG:4326、lon,lat、无投影坐标"));
    }

    QSet<qint64> roadIds;
    roadIds.reserve(data.roads.size());
    for (const NavRoad &road : data.roads) {
        if (road.sourceWayId == 0)
            return fail(error, QStringLiteral("路网记录缺少源 way ID"));
        if (roadIds.contains(road.sourceWayId))
            return fail(error, QStringLiteral("源 way ID 重复: %1").arg(road.sourceWayId));
        roadIds.insert(road.sourceWayId);
        if (road.points.size() < 2)
            return fail(error, QStringLiteral("路网 %1 少于两个点").arg(road.sourceWayId));
        for (const NavPoint &point : road.points) {
            if (point.nodeId == 0)
                return fail(error, QStringLiteral("路网 %1 含空节点 ID").arg(road.sourceWayId));
            if (!validCoordinate(point.lon, point.lat))
                return fail(error, QStringLiteral("路网 %1 含无效坐标").arg(road.sourceWayId));
        }
    }

    QSet<qint64> poiIds;
    poiIds.reserve(data.pois.size());
    for (const NavPoi &poi : data.pois) {
        if (poi.sourceNodeId == 0)
            return fail(error, QStringLiteral("POI 记录缺少源 node ID"));
        if (poiIds.contains(poi.sourceNodeId))
            return fail(error, QStringLiteral("源 node ID 重复: %1").arg(poi.sourceNodeId));
        poiIds.insert(poi.sourceNodeId);
        if (!validCoordinate(poi.lon, poi.lat))
            return fail(error, QStringLiteral("POI %1 含无效坐标").arg(poi.sourceNodeId));
    }
    return true;
}

} // namespace

bool NavWriter::write(QIODevice &out, const NavDataset &data, QString *error,
                      std::function<void(double)> progress,
                      std::atomic_bool *cancel)
{
    if (!out.isWritable())
        return fail(error, QStringLiteral("输出设备不可写"));
    if (out.size() != 0)
        return fail(error, QStringLiteral("输出设备必须为空文件（请使用 QSaveFile 或新文件）"));
    if (cancelled(cancel))
        return fail(error, QStringLiteral("写入已取消"));
    if (!validateData(data, error))
        return false;

    QVector<const NavRoad *> roads;
    roads.reserve(data.roads.size());
    for (const NavRoad &road : data.roads)
        roads.append(&road);
    std::sort(roads.begin(), roads.end(), [](const NavRoad *a, const NavRoad *b) {
        return a->sourceWayId < b->sourceWayId;
    });

    QVector<const NavPoi *> pois;
    pois.reserve(data.pois.size());
    for (const NavPoi &poi : data.pois)
        pois.append(&poi);
    std::sort(pois.begin(), pois.end(), [](const NavPoi *a, const NavPoi *b) {
        return a->sourceNodeId < b->sourceNodeId;
    });

    NavFileInfo info = data.info;
    info.version = kFormatVersion;
    info.fileSize = 0;
    info.createdAtMs = info.createdAtMs >= 0
        ? info.createdAtMs : QDateTime::currentMSecsSinceEpoch();
    info.flags = kHeaderFlagCanonicalOrder;
    info.flags |= info.bounds.valid ? kHeaderFlagBoundsValid : 0;
    info.crsEpsg = kCrsWgs84;
    info.axisOrder = kAxisOrderLonLat;
    info.projection = kProjectionNone;
    if (info.generator.isEmpty())
        info.generator = QStringLiteral("osm_workbench 0.1");
    info.roadCount = quint64(roads.size());
    info.poiCount = quint64(pois.size());

    QMap<QString, QVector<NavNameRef>> names;
    for (qsizetype i = 0; i < roads.size(); ++i) {
        const NavRoad &road = *roads.at(i);
        addNameRef(names, road.name,
                   {NavElementKind::Road, road.sourceWayId, quint32(i)});
        if (normalizeNavName(road.ref) != normalizeNavName(road.name)) {
            addNameRef(names, road.ref,
                       {NavElementKind::Road, road.sourceWayId, quint32(i)});
        }
    }
    for (qsizetype i = 0; i < pois.size(); ++i) {
        const NavPoi &poi = *pois.at(i);
        addNameRef(names, poi.name,
                   {NavElementKind::Poi, poi.sourceNodeId, quint32(i)});
    }

    if (out.write(QByteArray(int(kHeaderSize), '\0')) != int(kHeaderSize))
        return fail(error, QStringLiteral("无法预留文件头"));

    info.metadataOffset = quint64(out.pos());
    const QByteArray metadata = wire::encodeMetadata(info, error);
    if (metadata.isNull()) {
        if (error && error->isEmpty())
            *error = QStringLiteral("元数据序列化失败");
        return false;
    }
    info.metadataLength = quint64(metadata.size());
    if (out.write(metadata) != metadata.size())
        return fail(error, QStringLiteral("元数据段写入不完整"));
    if (cancelled(cancel))
        return fail(error, QStringLiteral("写入已取消"));

    QVector<NavIdIndexEntry> idEntries;
    idEntries.reserve(roads.size() + pois.size());

    const qint64 totalSteps = qint64(roads.size()) + qint64(pois.size())
        + qint64(roads.size()) + qint64(pois.size()) + qint64(names.size());
    qint64 completedSteps = 0;
    const auto step = [&]() -> bool {
        ++completedSteps;
        if (cancelled(cancel))
            return false;
        if (progress && totalSteps > 0)
            progress(double(completedSteps) / double(totalSteps));
        return true;
    };

    info.roadSectionOffset = quint64(out.pos());
    for (qsizetype i = 0; i < roads.size(); ++i) {
        const NavRoad &road = *roads.at(i);
        const quint64 recordOffset = quint64(out.pos());
        const QByteArray payload = serializeRoad(road, error);
        if (payload.isNull() || !writeRecord(out, payload, error))
            return false;
        NavIdIndexEntry entry;
        entry.kind = NavElementKind::Road;
        entry.sourceId = road.sourceWayId;
        entry.recordOffset = recordOffset;
        entry.recordLength = quint32(payload.size());
        entry.recordOrdinal = quint32(i);
        idEntries.append(entry);
        if (!step())
            return fail(error, QStringLiteral("写入已取消"));
    }
    info.roadSectionLength = quint64(out.pos()) - info.roadSectionOffset;

    info.poiSectionOffset = quint64(out.pos());
    for (qsizetype i = 0; i < pois.size(); ++i) {
        const NavPoi &poi = *pois.at(i);
        const quint64 recordOffset = quint64(out.pos());
        const QByteArray payload = serializePoi(poi, error);
        if (payload.isNull() || !writeRecord(out, payload, error))
            return false;
        NavIdIndexEntry entry;
        entry.kind = NavElementKind::Poi;
        entry.sourceId = poi.sourceNodeId;
        entry.recordOffset = recordOffset;
        entry.recordLength = quint32(payload.size());
        entry.recordOrdinal = quint32(i);
        idEntries.append(entry);
        if (!step())
            return fail(error, QStringLiteral("写入已取消"));
    }
    info.poiSectionLength = quint64(out.pos()) - info.poiSectionOffset;

    info.idIndexOffset = quint64(out.pos());
    info.idIndexCount = quint64(idEntries.size());
    {
        QDataStream stream(&out);
        wire::configureStream(stream);
        for (const NavIdIndexEntry &entry : idEntries) {
            stream << quint8(entry.kind)
                   << quint8(0)
                   << quint16(0)
                   << entry.sourceId
                   << entry.recordOffset
                   << entry.recordLength
                   << entry.recordOrdinal
                   << quint32(0);
            if (!step())
                return fail(error, QStringLiteral("写入已取消"));
        }
        if (stream.status() != QDataStream::Ok)
            return fail(error, QStringLiteral("ID 索引写入失败"));
    }
    info.idIndexLength = quint64(out.pos()) - info.idIndexOffset;

    info.nameIndexOffset = quint64(out.pos());
    info.nameIndexCount = quint64(names.size());
    {
        QDataStream stream(&out);
        wire::configureStream(stream);
        for (auto it = names.cbegin(); it != names.cend(); ++it) {
            if (!wire::writeString(stream, it.key(), error))
                return false;
            stream << quint32(it.value().size());
            for (const NavNameRef &ref : it.value()) {
                stream << quint8(ref.kind)
                       << quint8(0)
                       << quint16(0)
                       << ref.sourceId
                       << ref.recordOrdinal
                       << quint32(0);
            }
            if (stream.status() != QDataStream::Ok)
                return fail(error, QStringLiteral("名称索引写入失败"));
            if (!step())
                return fail(error, QStringLiteral("写入已取消"));
        }
    }
    info.nameIndexLength = quint64(out.pos()) - info.nameIndexOffset;
    info.fileSize = quint64(out.pos());

    if (!wire::writeHeader(out, info, error))
        return false;
    if (cancelled(cancel))
        return fail(error, QStringLiteral("写入已取消"));
    if (progress)
        progress(1.0);
    if (error)
        error->clear();
    return true;
}

} // namespace osm::nav
