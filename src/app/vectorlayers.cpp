#include "vectorlayers.h"
#include "io/format/navreader.h"
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>

#include "io/provider/DataProvider.h"
#include "io/provider/DataProviderRegistry.h"
#include "io/provider/DataSourceURI.h"

#include <QtCore/qstringlist.h>
#include <QtGui/qpolygon.h>

#include <algorithm>
#include <cmath>
#include <cstring>

namespace app {

namespace {

constexpr double kWebMercatorRadius = 6378137.0;
constexpr int kMaxWkbDepth = 32;

// ---------------------------------------------------------------------------
// 坐标换算
// ---------------------------------------------------------------------------

QPointF fromWebMercator(const QPointF &point)
{
    const double lon = point.x() * 180.0 / (M_PI * kWebMercatorRadius);
    const double lat = std::atan(std::sinh(point.y() / kWebMercatorRadius)) * 180.0 / M_PI;
    return QPointF(lon, lat);
}

// ---------------------------------------------------------------------------
// WKB 读取
// ---------------------------------------------------------------------------

class WkbCursor
{
public:
    WkbCursor(const char *data, qsizetype size)
        : mData(data)
        , mSize(size)
    {
    }

    bool readByte(quint8 *value)
    {
        if (!canRead(1))
            return false;
        *value = static_cast<quint8>(mData[mPos++]);
        return true;
    }

    bool readUInt32(bool little, quint32 *value)
    {
        if (!canRead(4))
            return false;
        const auto *bytes = reinterpret_cast<const quint8 *>(mData + mPos);
        quint32 raw = 0;
        if (little) {
            raw = quint32(bytes[0]) | (quint32(bytes[1]) << 8) | (quint32(bytes[2]) << 16)
                | (quint32(bytes[3]) << 24);
        } else {
            raw = quint32(bytes[3]) | (quint32(bytes[2]) << 8) | (quint32(bytes[1]) << 16)
                | (quint32(bytes[0]) << 24);
        }
        mPos += 4;
        *value = raw;
        return true;
    }

    bool readDouble(bool little, double *value)
    {
        if (!canRead(8))
            return false;
        const auto *bytes = reinterpret_cast<const quint8 *>(mData + mPos);
        quint8 ordered[8];
        for (int i = 0; i < 8; ++i)
            ordered[little ? i : 7 - i] = bytes[i];
        std::memcpy(value, ordered, sizeof(double));
        mPos += 8;
        return true;
    }

    bool skip(qsizetype count)
    {
        if (!canRead(count))
            return false;
        mPos += count;
        return true;
    }

    bool canRead(qsizetype count) const { return count >= 0 && mPos + count <= mSize; }
    void rewind() { mPos = 0; }

private:
    const char *mData = nullptr;
    qsizetype mSize = 0;
    qsizetype mPos = 0;
};

struct CoordinateSystem
{
    bool little = true;
    int extraOrdinates = 0;   // Z/M 附加坐标个数
};

/** 把 OGC 类型码拆成基础类型 + 维度标志（兼容 1000/2000/3000 偏移与 EWKB 标志位）。 */
quint32 baseType(quint32 rawType, int *extraOrdinates)
{
    bool hasZ = false;
    bool hasM = false;
    if ((rawType & 0x80000000u) != 0) {
        hasZ = true;
        rawType &= ~0x80000000u;
    }
    if ((rawType & 0x40000000u) != 0) {
        hasM = true;
        rawType &= ~0x40000000u;
    }
    // EWKB 的 SRID 标志由调用方消费，这里不再处理
    quint32 type = rawType & 0x0FFFFFFFu;
    if (type >= 3000) {
        type -= 3000;
        hasZ = hasM = true;
    } else if (type >= 2000) {
        type -= 2000;
        hasM = true;
    } else if (type >= 1000) {
        type -= 1000;
        hasZ = true;
    }
    if (extraOrdinates)
        *extraOrdinates = (hasZ ? 1 : 0) + (hasM ? 1 : 0);
    return type;
}

bool readPosition(WkbCursor &cursor, const CoordinateSystem &cs,
                  const std::function<QPointF(QPointF)> &transform,
                  WkbDecodeResult *result, QPointF *out)
{
    double x = 0;
    double y = 0;
    if (!cursor.readDouble(cs.little, &x) || !cursor.readDouble(cs.little, &y))
        return false;
    if (cs.extraOrdinates > 0
        && !cursor.skip(qsizetype(sizeof(double)) * cs.extraOrdinates))
        return false;

    QPointF point(x, y);
    if (transform)
        point = transform(point);
    if (!std::isfinite(point.x()) || !std::isfinite(point.y()))
        return false;

    if (result) {
        if (!result->boundsValid) {
            result->minLon = result->maxLon = point.x();
            result->minLat = result->maxLat = point.y();
            result->boundsValid = true;
        } else {
            result->minLon = std::min(result->minLon, point.x());
            result->maxLon = std::max(result->maxLon, point.x());
            result->minLat = std::min(result->minLat, point.y());
            result->maxLat = std::max(result->maxLat, point.y());
        }
    }
    *out = point;
    return true;
}

bool readHeader(WkbCursor &cursor, CoordinateSystem *cs, quint32 *type, QString *error)
{
    quint8 order = 0;
    if (!cursor.readByte(&order) || (order != 0 && order != 1)) {
        if (error)
            *error = QStringLiteral("WKB 字节序标记非法");
        return false;
    }
    cs->little = order == 1;

    quint32 raw = 0;
    if (!cursor.readUInt32(cs->little, &raw)) {
        if (error)
            *error = QStringLiteral("WKB 头部被截断");
        return false;
    }
    if ((raw & 0x20000000u) != 0) {   // EWKB: 带 SRID，跳过 4 字节
        raw &= ~0x20000000u;
        quint32 srid = 0;
        if (!cursor.readUInt32(cs->little, &srid)) {
            if (error)
                *error = QStringLiteral("WKB 的 SRID 头被截断");
            return false;
        }
    }
    *type = baseType(raw, &cs->extraOrdinates);
    return true;
}

bool decodeGeometry(WkbCursor &cursor, const std::function<QPointF(QPointF)> &transform,
                    WkbDecodeResult *result, QString *error, int depth)
{
    if (depth > kMaxWkbDepth) {
        if (error)
            *error = QStringLiteral("WKB 嵌套层级过深");
        return false;
    }

    CoordinateSystem cs;
    quint32 type = 0;
    if (!readHeader(cursor, &cs, &type, error))
        return false;

    const auto readCount = [&](quint32 *count) {
        if (!cursor.readUInt32(cs.little, count)) {
            if (error)
                *error = QStringLiteral("WKB 要素个数被截断");
            return false;
        }
        if (*count > 50000000u) {
            if (error)
                *error = QStringLiteral("WKB 声明的要素个数异常");
            return false;
        }
        return true;
    };

    switch (type) {
    case 1: {   // Point
        QPointF point;
        if (!readPosition(cursor, cs, transform, result, &point)) {
            if (error)
                *error = QStringLiteral("WKB 点坐标被截断");
            return false;
        }
        if (result)
            result->points.append(point);
        return true;
    }
    case 2: {   // LineString
        quint32 count = 0;
        if (!readCount(&count))
            return false;
        QPolygonF part;
        part.reserve(qsizetype(count));
        for (quint32 i = 0; i < count; ++i) {
            QPointF point;
            if (!readPosition(cursor, cs, transform, result, &point)) {
                if (error)
                    *error = QStringLiteral("WKB 折线坐标被截断");
                return false;
            }
            part.append(point);
        }
        if (result && part.size() >= 2) {
            result->lines.addPolygon(part);
            result->hasLine = true;
        }
        return true;
    }
    case 3: {   // Polygon
        quint32 ringCount = 0;
        if (!readCount(&ringCount))
            return false;
        for (quint32 r = 0; r < ringCount; ++r) {
            quint32 count = 0;
            if (!readCount(&count))
                return false;
            QPolygonF ring;
            ring.reserve(qsizetype(count));
            for (quint32 i = 0; i < count; ++i) {
                QPointF point;
                if (!readPosition(cursor, cs, transform, result, &point)) {
                    if (error)
                        *error = QStringLiteral("WKB 多边形坐标被截断");
                    return false;
                }
                ring.append(point);
            }
            if (result && ring.size() >= 3) {
                result->areas.addPolygon(ring);
                result->areas.closeSubpath();
                result->hasArea = true;
            }
        }
        return true;
    }
    case 4:     // MultiPoint
    case 5:     // MultiLineString
    case 6:     // MultiPolygon
    case 7: {   // GeometryCollection
        quint32 count = 0;
        if (!readCount(&count))
            return false;
        for (quint32 i = 0; i < count; ++i) {
            if (!decodeGeometry(cursor, transform, result, error, depth + 1))
                return false;
        }
        return true;
    }
    default:
        if (error)
            *error = QStringLiteral("不支持的 WKB 几何类型码：%1").arg(type);
        return false;
    }
}

void includeBounds(osm::Bounds *bounds, const QRectF &rect)
{
    // 注意：不能只判 QRectF::isValid()——单点要素的包围盒宽高都是 0，
    // isValid() 会返回 false，点图层就会永远没有范围、也无法「缩放到图层」。
    if (!std::isfinite(rect.left()) || !std::isfinite(rect.right())
        || !std::isfinite(rect.top()) || !std::isfinite(rect.bottom()))
        return;
    if (!bounds->valid) {
        bounds->valid = true;
        bounds->minLon = rect.left();
        bounds->maxLon = rect.right();
        bounds->minLat = rect.top();
        bounds->maxLat = rect.bottom();
        return;
    }
    bounds->minLon = std::min(bounds->minLon, rect.left());
    bounds->maxLon = std::max(bounds->maxLon, rect.right());
    bounds->minLat = std::min(bounds->minLat, rect.top());
    bounds->maxLat = std::max(bounds->maxLat, rect.bottom());
}

} // namespace

bool isGeographicCrs(const core::CoordinateReferenceSystem &crs)
{
    const long code = crs.epsgCode();
    // 4326 WGS84、4490 CGCS2000：都是经纬度（十进制度），可直接当经纬度用。
    return code == 4326 || code == 4490;
}

bool isSupportedCrs(const core::CoordinateReferenceSystem &crs)
{
    const long code = crs.epsgCode();
    // 3857 / 900913：Web 墨卡托，反算只需一次双曲函数，不引入 PROJ。
    return isGeographicCrs(crs) || code == 3857 || code == 900913;
}

QString supportedCrsList()
{
    return QStringLiteral("EPSG:4326（WGS 84）、EPSG:4490（CGCS2000）、"
                          "EPSG:3857 / 900913（Web 墨卡托）");
}

bool isSupportedGeometryType(core::WkbType type)
{
    switch (type) {
    case core::WkbType::Point:
    case core::WkbType::LineString:
    case core::WkbType::Polygon:
    case core::WkbType::MultiPoint:
    case core::WkbType::MultiLineString:
    case core::WkbType::MultiPolygon:
    case core::WkbType::GeometryCollection:
        return true;
    case core::WkbType::Unknown:
        break;
    }
    return false;
}

QString unsupportedTableReason(const DatabaseTable &table)
{
    if (!table.spatial) {
        return QStringLiteral("「%1」是普通属性表（没有几何列），不能作为地图图层导入。\n"
                              "可以右键选择「执行 SQL」查看或维护它的内容。")
            .arg(table.displayName());
    }
    if (!table.issue.isEmpty())
        return table.issue;

    bool typeKnown = false;
    const core::WkbType type = core::wkbTypeFromName(table.wkbTypeName, &typeKnown);
    if (typeKnown && type != core::WkbType::Unknown && !isSupportedGeometryType(type)) {
        return QStringLiteral("「%1」的几何类型 %2 暂不支持导入。")
            .arg(table.displayName(), table.wkbTypeName);
    }

    if (table.crsAuthId.trimmed().isEmpty()) {
        return QStringLiteral("「%1」没有声明坐标系（SRID 为空），无法定位到地图上。")
            .arg(table.displayName());
    }
    const auto crs = core::CoordinateReferenceSystem::fromAuthId(table.crsAuthId);
    if (!crs.isValid()) {
        return QStringLiteral("「%1」的坐标系标识无法识别：%2")
            .arg(table.displayName(), table.crsAuthId);
    }
    if (!isSupportedCrs(crs)) {
        return QStringLiteral("「%1」使用的坐标系 %2 暂不支持导入。\n当前支持：%3。")
            .arg(table.displayName(), table.crsAuthId, supportedCrsList());
    }
    return {};
}

bool decodeWkbGeometry(const QByteArray &wkb, WkbDecodeResult *result, QString *error,
                       const std::function<QPointF(QPointF)> &transform)
{
    if (error)
        error->clear();
    if (!result) {
        if (error)
            *error = QStringLiteral("输出参数为空");
        return false;
    }
    *result = WkbDecodeResult{};
    if (wkb.isEmpty())
        return true;
    result->areas.setFillRule(Qt::OddEvenFill);

    WkbCursor cursor(wkb.constData(), wkb.size());
    if (!decodeGeometry(cursor, transform, result, error, 0))
        return false;
    result->areas.setFillRule(Qt::OddEvenFill);
    return true;
}

QRectF WkbDecodeResult::bounds() const
{
    if (!boundsValid)
        return {};
    return QRectF(QPointF(minLon, minLat), QPointF(maxLon, maxLat));
}

VectorLayerResult buildVectorLayerFromProvider(std::unique_ptr<core::DataProvider> provider,
                                               const QString &displayName,
                                               const QString &sourceText,
                                               const QString &layerId,
                                               std::atomic_bool *cancel)
{
    VectorLayerResult result;
    result.layerId = layerId;
    result.displayName = displayName;
    result.sourceText = sourceText;
    if (!provider) {
        result.error = QStringLiteral("数据源为空，无法作为图层导入。");
        return result;
    }
    if (!provider->isValid()) {
        result.error = provider->lastError().isEmpty()
                           ? QStringLiteral("数据源打不开，无法作为图层导入。")
                           : provider->lastError();
        return result;
    }

    const auto crs = provider->crs();
    if (!crs.isValid()) {
        result.error = QStringLiteral("「%1」无法确定坐标系（SRID 为空），不能定位到地图上。")
                           .arg(result.displayName);
        provider->close();
        return result;
    }
    if (!isSupportedCrs(crs)) {
        result.error = QStringLiteral("「%1」使用的坐标系 %2 暂不支持导入。\n当前支持：%3。")
                           .arg(result.displayName, crs.authId(), supportedCrsList());
        provider->close();
        return result;
    }

    const core::WkbType wkbType = provider->wkbType();
    if (wkbType != core::WkbType::Unknown && !isSupportedGeometryType(wkbType)) {
        result.error = QStringLiteral("「%1」的几何类型 %2 暂不支持导入。")
                           .arg(result.displayName, core::wkbTypeName(wkbType));
        provider->close();
        return result;
    }

    result.crsAuthId = crs.authId();
    result.geometryTypeName = core::wkbTypeName(wkbType);
    result.featureCount = provider->featureCount();

    // 坐标换算：经纬度直通，Web 墨卡托反算；其他坐标系已在上面拒绝。
    std::function<QPointF(QPointF)> transform;
    if (!isGeographicCrs(crs))
        transform = [](QPointF point) { return fromWebMercator(point); };

    auto scene = std::make_shared<MapScene>();
    core::Feature feature;
    qint64 imported = 0;
    qint64 skipped = 0;
    const auto fields = provider->fields();
    const int tagsField = fields.indexOf("osm_tags");
    const bool exportedTags = tagsField >= 0 && fields.indexOf("source_id") >= 0 && fields.indexOf("osm_type") >= 0;
    const int pageSize = 16384;
    std::optional<qint64> after;
    bool cancelled = false;
    QString iterationError;

    // 迭代器必须在 provider->close() 之前析构。
    // PostgreSQL 的 QSqlQuery 内部持有 QSqlDriver 指针，provider->close() 会
    // removeDatabase()；若此时查询对象还活着，它析构访问的就是已经释放的驱动，
    // 表现为 Qt6Sql.dll 里的 0xC0000005（导入完成后立刻闪退）。
    // 顺带在 SQL 层就加上 LIMIT：否则 PostGIS 会把整表结果读到客户端，
    // 大表导入时内存会先被撑爆，而不是像这里一样稳定地截断。
    while (true) {
        int received = 0;
        auto iterator = provider->getFeatures(core::FeatureRequest().setPage(after, pageSize));
        while (iterator.nextFeature(feature)) {
            if (cancel && cancel->load(std::memory_order_relaxed)) {
                cancelled = true;
                break;
            }
            ++received;
            after = feature.id().value();

            const QByteArray wkb = feature.geometry().asWkb();
            WkbDecodeResult decoded;
            QString decodeError;
            if (wkb.isEmpty()
                || !decodeWkbGeometry(wkb, &decoded, &decodeError, transform)) {
                ++skipped;
                continue;
            }

            QVector<osm::Tag> tags;
            const auto &attributes = feature.attributes();
            if (exportedTags) {
                const auto object = QJsonDocument::fromJson(attributes.value(tagsField).toString().toUtf8()).object();
                for (auto it = object.begin(); it != object.end(); ++it)
                    tags.append({it.key(), it.value().toString()});
            } else {
                for (int i = 0; i < fields.count() && i < attributes.size(); ++i)
                    if (!attributes[i].isNull()) tags.append({fields.at(i).name(), attributes[i].toString()});
            }
            for (const auto &tag : tags) ++scene->tagKeyCounts[tag.key];
            const qint64 id = feature.id().value();
            for (const QPointF &point : std::as_const(decoded.points)) {
                if (!tags.isEmpty()) scene->pointTags.insert(scene->points.size(), tags);
                scene->points.append(point);
                scene->pointIds.append(id);
            }
            if (decoded.boundsValid)
                includeBounds(&scene->bounds, decoded.bounds());
            if (decoded.hasArea && !decoded.areas.isEmpty()) {
                MapFeature mapFeature;
                mapFeature.id = id;
                mapFeature.tags = tags;
                mapFeature.path = decoded.areas;
                mapFeature.path.setFillRule(Qt::OddEvenFill);
                mapFeature.bounds = decoded.areas.boundingRect();
                mapFeature.style = MapFeature::Generic;
                mapFeature.layer = 2;
                mapFeature.area = true;
                includeBounds(&scene->bounds, mapFeature.bounds);
                scene->features.append(std::move(mapFeature));
            }
            if (decoded.hasLine && !decoded.lines.isEmpty()) {
                MapFeature mapFeature;
                mapFeature.id = id;
                mapFeature.tags = tags;
                mapFeature.path = decoded.lines;
                mapFeature.bounds = decoded.lines.boundingRect();
                mapFeature.style = MapFeature::Generic;
                mapFeature.layer = 1;
                mapFeature.area = false;
                includeBounds(&scene->bounds, mapFeature.bounds);
                scene->features.append(std::move(mapFeature));
            }
            ++imported;
        }
        iterationError = iterator.lastError();
        iterator.close();
        if (cancelled || !iterationError.isEmpty() || received < pageSize) break;
    }   // 迭代器在这里析构，之后才允许关连接
    provider->close();

    if (cancelled) {
        result.error = QStringLiteral("已取消导入");
        return result;
    }
    if (!iterationError.isEmpty()) {
        result.error = QStringLiteral("读取「%1」失败：%2").arg(result.displayName, iterationError);
        return result;
    }
    if (imported == 0) {
        result.error = skipped > 0
            ? QStringLiteral("「%1」的 %2 个要素都没有可用的几何。")
                  .arg(result.displayName).arg(skipped)
            : QStringLiteral("「%1」里没有要素，暂时没有可显示的内容。").arg(result.displayName);
        return result;
    }

    scene->densePoints = true;   // 数据库点图层不受 OSM 的点密度保护限制
    if (!prepareMapScene(*scene)) {
        result.error = QStringLiteral("构建「%1」的显示索引失败。").arg(result.displayName);
        return result;
    }

    result.importedCount = imported;
    result.skippedCount = skipped;
    QStringList notes;
    if (skipped > 0)
        notes.append(QStringLiteral("%1 个要素几何为空或无法解析，已跳过。").arg(skipped));
    if (!notes.isEmpty())
        result.warning = notes.join(QLatin1Char('\n'));

    result.scene = scene;
    return result;
}

VectorLayerResult buildVectorLayer(const DatabaseTable &table,
                                   const core::DataProviderRegistry &registry,
                                   std::atomic_bool *cancel)
{
    VectorLayerResult result;
    result.layerId = table.layerId();
    result.displayName = table.displayName();
    result.sourceText = table.sourceText();
    result.crsAuthId = table.crsAuthId;
    result.geometryTypeName = table.wkbTypeName;

    const QString reason = unsupportedTableReason(table);
    if (!reason.isEmpty()) {
        result.error = reason;
        return result;
    }

    const QString providerKey = table.providerKey.trimmed().toLower();
    if (!registry.contains(providerKey)) {
        result.error = QStringLiteral("未知的数据源类型：%1").arg(providerKey);
        return result;
    }

    QString error;
    auto provider = registry.createProvider(dataSourceUri(table), &error);
    if (!provider) {
        result.error = error;
        return result;
    }

    return buildVectorLayerFromProvider(std::move(provider), table.displayName(),
                                        table.sourceText(), table.layerId(), cancel);
}

VectorLayerResult buildNavigationLayer(const QString &path, std::atomic_bool *cancel,
                                       const std::function<void(double)> &progress)
{
    VectorLayerResult result;
    const QFileInfo info(path);
    result.sourceText = info.canonicalFilePath();
    result.layerId = QStringLiteral("osmnav:") + result.sourceText;
    result.displayName = info.fileName();
    result.crsAuthId = QStringLiteral("EPSG:4326");
    result.geometryTypeName = QStringLiteral("Point / LineString");
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        result.error = file.errorString();
        return result;
    }

    osm::nav::NavDataset data;
    osm::nav::NavReader reader;
    if (!reader.read(file, data, nullptr, &result.error, [&](double value) {
        if (progress) progress(value * 0.65);
    }, cancel)) return result;

    const auto cancelled = [&] { return cancel && cancel->load(); };
    const auto appendTag = [](QVector<osm::Tag> &tags, const QString &key, const QString &value) {
        if (!value.isEmpty()) tags.append(osm::Tag{key, value});
    };
    result.featureCount = data.roads.size() + data.pois.size();
    auto scene = std::make_shared<MapScene>();
    scene->densePoints = true;
    scene->features.reserve(data.roads.size());
    scene->points.reserve(data.pois.size());
    scene->pointIds.reserve(data.pois.size());
    using namespace osm::nav;
    for (const auto &road : data.roads) {
        if (cancelled()) return result;
        MapFeature feature;
        feature.id = road.sourceWayId;
        feature.layer = 1;
        feature.referenceCount = road.points.size();
        feature.style = (road.roadClass >= NavRoadClass::Motorway && road.roadClass <= NavRoadClass::Primary)
            ? MapFeature::MajorRoad : MapFeature::Road;
        feature.path.moveTo(road.points.first().lon, road.points.first().lat);
        for (qsizetype i = 1; i < road.points.size(); ++i)
            feature.path.lineTo(road.points[i].lon, road.points[i].lat);
        feature.bounds = feature.path.boundingRect();
        includeBounds(&scene->bounds, feature.bounds);

        auto &tags = feature.tags;
        appendTag(tags, "name", road.name);
        appendTag(tags, "ref", road.ref);
        appendTag(tags, "highway", road.highway);
        const auto direction = road.direction == NavRoadDirection::Forward ? "yes"
                             : road.direction == NavRoadDirection::Backward ? "-1" : "no";
        appendTag(tags, "oneway", QString::fromLatin1(direction));
        if (road.speedLimitKph) appendTag(tags, "maxspeed", QString::number(road.speedLimitKph));
        if (road.flags & kRoadFlagBridge) appendTag(tags, "bridge", "yes");
        if (road.flags & kRoadFlagTunnel) appendTag(tags, "tunnel", "yes");
        if (road.flags & kRoadFlagRoundabout) appendTag(tags, "junction", "roundabout");
        appendTag(tags, "start_node", QString::number(road.startNodeId()));
        appendTag(tags, "end_node", QString::number(road.endNodeId()));
        for (const auto &tag : tags) ++scene->tagKeyCounts[tag.key];
        scene->features.append(std::move(feature));
    }

    const QStringList categoryKeys{"category", "amenity", "shop", "tourism", "leisure", "office",
                                   "healthcare", "historic", "public_transport"};
    for (const auto &poi : data.pois) {
        if (cancelled()) return result;
        QVector<osm::Tag> tags;
        appendTag(tags, "name", poi.name);
        appendTag(tags, categoryKeys.value(int(poi.category), QStringLiteral("category")), poi.categoryValue);
        appendTag(tags, "address", poi.address);
        const QPointF point(poi.lon, poi.lat);
        includeBounds(&scene->bounds, QRectF(point, point));
        if (!tags.isEmpty()) scene->pointTags.insert(scene->points.size(), tags);
        for (const auto &tag : tags) ++scene->tagKeyCounts[tag.key];
        scene->points.append(point);
        scene->pointIds.append(poi.sourceNodeId);
    }
    if (!result.featureCount) {
        result.error = QObject::tr("文件中没有道路或 POI。");
        return result;
    }
    data = {};
    if (!prepareMapScene(*scene, cancel, [&](double value) {
        if (progress) progress(0.7 + value * 0.3);
    })) return result;
    result.importedCount = result.featureCount;
    result.scene = std::move(scene);
    return result;
}

} // namespace app
