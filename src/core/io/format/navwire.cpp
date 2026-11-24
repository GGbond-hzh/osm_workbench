// ============================================================================
// io/format/navwire.cpp —— .osmnav 底层字节布局实现
// 所属：src/core/io/format（osm_core 静态库）
// 说明：所有字段按 LittleEndian 固定宽度写入；QString 统一为
//       u32 UTF-8 字节数 + 字节内容。记录段的内容由 NavWriter/NavReader 处理，
//       本文件只负责文件头、范围校验和元数据 key/value 表。
// ============================================================================

#include "io/format/navwire.h"
#include "io/format/navformat.h"

#include <QBuffer>
#include <QDataStream>
#include <QIODevice>
#include <QMap>
#include <QSet>

#include <cstring>
#include <limits>

namespace osm::nav::wire {

namespace {

bool fail(QString *error, const QString &message)
{
    if (error)
        *error = message;
    return false;
}

bool validRange(quint64 offset, quint64 length, quint64 fileSize)
{
    return offset >= kHeaderSize && offset <= fileSize && length <= fileSize - offset;
}

const QStringList &reservedMetadataKeys()
{
    static const QStringList keys{
        QStringLiteral("format"),
        QStringLiteral("source_file"),
        QStringLiteral("generator"),
        QStringLiteral("crs"),
        QStringLiteral("axis_order"),
        QStringLiteral("projection"),
    };
    return keys;
}

} // namespace

void configureStream(QDataStream &stream)
{
    stream.setVersion(QDataStream::Qt_6_5);
    stream.setByteOrder(QDataStream::LittleEndian);
}

bool writeString(QDataStream &stream, const QString &value, QString *error)
{
    const QByteArray bytes = value.toUtf8();
    if (quint64(bytes.size()) > std::numeric_limits<quint32>::max())
        return fail(error, QStringLiteral("字符串长度超过格式上限"));
    stream << quint32(bytes.size());
    if (!bytes.isEmpty() && stream.writeRawData(bytes.constData(), bytes.size()) != bytes.size())
        return fail(error, QStringLiteral("字符串写入失败"));
    return stream.status() == QDataStream::Ok;
}

bool readString(QDataStream &stream, QString &value, QString *error, quint32 maxBytes)
{
    quint32 size = 0;
    stream >> size;
    if (stream.status() != QDataStream::Ok)
        return fail(error, QStringLiteral("字符串长度读取失败"));
    if (size > maxBytes)
        return fail(error, QStringLiteral("字符串长度 %1 超过上限 %2").arg(size).arg(maxBytes));
    QByteArray bytes;
    bytes.resize(int(size));
    if (size > 0) {
        const int read = stream.readRawData(bytes.data(), int(size));
        if (read != int(size))
            return fail(error, QStringLiteral("字符串内容被截断"));
    }
    value = QString::fromUtf8(bytes);
    return true;
}

QByteArray encodeMetadata(const NavFileInfo &info, QString *error)
{
    QMap<QString, QString> entries;
    entries.insert(QStringLiteral("format"), QStringLiteral("osmnav/1"));
    entries.insert(QStringLiteral("source_file"), info.sourceFile);
    entries.insert(QStringLiteral("generator"), info.generator);
    entries.insert(QStringLiteral("crs"), QStringLiteral("EPSG:%1").arg(info.crsEpsg));
    entries.insert(QStringLiteral("axis_order"), QStringLiteral("lon,lat"));
    entries.insert(QStringLiteral("projection"), QStringLiteral("none"));
    for (auto it = info.metadata.cbegin(); it != info.metadata.cend(); ++it) {
        if (!reservedMetadataKeys().contains(it.key()))
            entries.insert(it.key(), it.value());
    }

    QByteArray payload;
    QBuffer buffer(&payload);
    if (!buffer.open(QIODevice::WriteOnly))
        return {};
    QDataStream stream(&buffer);
    configureStream(stream);
    stream << quint32(entries.size());
    for (auto it = entries.cbegin(); it != entries.cend(); ++it) {
        if (!writeString(stream, it.key(), error)
            || !writeString(stream, it.value(), error)) {
            return {};
        }
    }
    if (stream.status() != QDataStream::Ok) {
        fail(error, QStringLiteral("元数据序列化失败"));
        return {};
    }
    return payload;
}

bool readMetadata(QIODevice &device, NavFileInfo &info, QString *error)
{
    if (!validRange(info.metadataOffset, info.metadataLength, info.fileSize))
        return fail(error, QStringLiteral("元数据段越界"));
    if (info.metadataLength > quint64(std::numeric_limits<int>::max()))
        return fail(error, QStringLiteral("元数据段超出当前进程可读范围"));

    if (!device.seek(qint64(info.metadataOffset)))
        return fail(error, QStringLiteral("无法定位元数据段"));
    QByteArray payload;
    payload.resize(int(info.metadataLength));
    if (device.read(payload.data(), payload.size()) != payload.size())
        return fail(error, QStringLiteral("元数据段被截断"));

    QDataStream stream(payload);
    configureStream(stream);
    quint32 count = 0;
    stream >> count;
    if (stream.status() != QDataStream::Ok)
        return fail(error, QStringLiteral("元数据计数读取失败"));

    info.metadata.clear();
    QSet<QString> seen;
    bool formatSeen = false;
    for (quint32 i = 0; i < count; ++i) {
        QString key;
        QString value;
        if (!readString(stream, key, error, 1024u * 1024u)
            || !readString(stream, value, error, 4u * 1024u * 1024u)) {
            return false;
        }
        if (seen.contains(key))
            return fail(error, QStringLiteral("元数据键重复: %1").arg(key));
        seen.insert(key);
        if (key == QLatin1String("format")) {
            formatSeen = true;
            if (value != QLatin1String("osmnav/1"))
                return fail(error, QStringLiteral("不支持的格式标识: %1").arg(value));
        } else if (key == QLatin1String("source_file")) {
            info.sourceFile = value;
        } else if (key == QLatin1String("generator")) {
            info.generator = value;
        } else if (key == QLatin1String("crs")) {
            if (value != QStringLiteral("EPSG:%1").arg(info.crsEpsg))
                return fail(error, QStringLiteral("元数据坐标系与文件头不一致"));
        } else if (key == QLatin1String("axis_order")) {
            if (value != QLatin1String("lon,lat"))
                return fail(error, QStringLiteral("不支持的坐标轴顺序: %1").arg(value));
        } else if (key == QLatin1String("projection")) {
            if (value != QLatin1String("none"))
                return fail(error, QStringLiteral("不支持的投影: %1").arg(value));
        } else {
            info.metadata.insert(key, value);
        }
    }
    if (!formatSeen)
        return fail(error, QStringLiteral("元数据缺少 format 标识"));
    if (stream.status() != QDataStream::Ok || !stream.atEnd())
        return fail(error, QStringLiteral("元数据段长度与内容不一致"));
    return true;
}

bool writeHeader(QIODevice &device, const NavFileInfo &info, QString *error)
{
    QByteArray header(int(kHeaderSize), '\0');
    QBuffer buffer(&header);
    if (!buffer.open(QIODevice::ReadWrite))
        return fail(error, QStringLiteral("无法创建文件头缓冲"));
    QDataStream stream(&buffer);
    configureStream(stream);
    if (stream.writeRawData(kFileMagic, int(sizeof(kFileMagic))) != int(sizeof(kFileMagic)))
        return fail(error, QStringLiteral("文件头 magic 写入失败"));
    stream << info.version
           << quint16(kHeaderSize)
           << info.flags
           << info.fileSize
           << info.createdAtMs
           << info.bounds.minLon
           << info.bounds.minLat
           << info.bounds.maxLon
           << info.bounds.maxLat
           << info.metadataOffset
           << info.metadataLength
           << info.roadSectionOffset
           << info.roadSectionLength
           << info.roadCount
           << info.poiSectionOffset
           << info.poiSectionLength
           << info.poiCount
           << info.idIndexOffset
           << info.idIndexLength
           << info.idIndexCount
           << info.nameIndexOffset
           << info.nameIndexLength
           << info.nameIndexCount
           << info.crsEpsg
           << info.axisOrder
           << info.projection
           << quint16(0)
           << quint32(0)
           << quint32(0);
    for (double value : info.projectionParams)
        stream << value;
    const QByteArray tail(32, '\0');
    if (stream.writeRawData(tail.constData(), tail.size()) != tail.size())
        return fail(error, QStringLiteral("文件头保留字段写入失败"));
    if (stream.status() != QDataStream::Ok || header.size() != int(kHeaderSize))
        return fail(error, QStringLiteral("文件头序列化失败"));

    const qint64 endPosition = device.pos();
    if (!device.seek(0))
        return fail(error, QStringLiteral("无法回到文件头位置"));
    if (device.write(header) != header.size())
        return fail(error, QStringLiteral("文件头写入不完整"));
    if (!device.seek(endPosition))
        return fail(error, QStringLiteral("文件头写入后无法恢复写入位置"));
    return true;
}

bool readHeader(QIODevice &device, NavFileInfo &info, QString *error)
{
    if (!device.seek(0))
        return fail(error, QStringLiteral("无法定位文件头"));
    QByteArray header = device.read(int(kHeaderSize));
    if (header.size() != int(kHeaderSize))
        return fail(error, QStringLiteral("文件短于定长头"));
    if (std::memcmp(header.constData(), kFileMagic, sizeof(kFileMagic)) != 0)
        return fail(error, QStringLiteral("不是有效的 .osmnav 文件（magic 校验失败）"));

    QDataStream stream(header);
    configureStream(stream);
    if (stream.skipRawData(int(sizeof(kFileMagic))) != int(sizeof(kFileMagic)))
        return fail(error, QStringLiteral("文件头读取失败"));

    quint16 headerSize = 0;
    quint16 reserved16 = 0;
    quint32 reserved32a = 0;
    quint32 reserved32b = 0;
    stream >> info.version
           >> headerSize
           >> info.flags
           >> info.fileSize
           >> info.createdAtMs
           >> info.bounds.minLon
           >> info.bounds.minLat
           >> info.bounds.maxLon
           >> info.bounds.maxLat
           >> info.metadataOffset
           >> info.metadataLength
           >> info.roadSectionOffset
           >> info.roadSectionLength
           >> info.roadCount
           >> info.poiSectionOffset
           >> info.poiSectionLength
           >> info.poiCount
           >> info.idIndexOffset
           >> info.idIndexLength
           >> info.idIndexCount
           >> info.nameIndexOffset
           >> info.nameIndexLength
           >> info.nameIndexCount
           >> info.crsEpsg
           >> info.axisOrder
           >> info.projection
           >> reserved16
           >> reserved32a
           >> reserved32b;
    for (double &value : info.projectionParams)
        stream >> value;
    if (stream.status() != QDataStream::Ok)
        return fail(error, QStringLiteral("文件头字段读取失败"));
    if (info.version != kFormatVersion)
        return fail(error, QStringLiteral("不支持的格式版本: %1").arg(info.version));
    if (headerSize != kHeaderSize)
        return fail(error, QStringLiteral("不支持的定长头大小: %1").arg(headerSize));
    if (info.fileSize < kHeaderSize)
        return fail(error, QStringLiteral("文件长度字段无效"));
    if (device.size() > 0 && quint64(device.size()) != info.fileSize)
        return fail(error, QStringLiteral("文件长度字段与实际大小不一致"));
    if (info.crsEpsg != kCrsWgs84 || info.axisOrder != kAxisOrderLonLat
        || info.projection != kProjectionNone) {
        return fail(error, QStringLiteral("v1 只支持 EPSG:4326、lon,lat、无投影坐标"));
    }
    info.bounds.valid = (info.flags & kHeaderFlagBoundsValid) != 0;
    if (!info.bounds.valid) {
        info.bounds.minLon = info.bounds.minLat = 0.0;
        info.bounds.maxLon = info.bounds.maxLat = 0.0;
    }

    const auto rangeOk = [&info](quint64 offset, quint64 length) {
        return validRange(offset, length, info.fileSize);
    };
    if (!rangeOk(info.metadataOffset, info.metadataLength)
        || !rangeOk(info.roadSectionOffset, info.roadSectionLength)
        || !rangeOk(info.poiSectionOffset, info.poiSectionLength)
        || !rangeOk(info.idIndexOffset, info.idIndexLength)
        || !rangeOk(info.nameIndexOffset, info.nameIndexLength)) {
        return fail(error, QStringLiteral("文件段偏移或长度越界"));
    }
    if (info.metadataOffset != kHeaderSize)
        return fail(error, QStringLiteral("v1 元数据段必须紧接定长头"));
    return true;
}

} // namespace osm::nav::wire
