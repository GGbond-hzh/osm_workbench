#include "qualityevidence.h"
#include "data/geometry/Geometry.h"
#include "data/geometry/WkbType.h"
#include "io/parser/osmparser.h"
#include "io/format/osmbinaryreader.h"
#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonParseError>
#include <QPointF>
#include <QSet>
#include <algorithm>
#include <cmath>
#include <limits>
#include <stdexcept>

namespace osm::qa {
namespace {
constexpr double pi = 3.14159265358979323846, radius = 6371008.8;
using Type = RelationMember::Type;
void require(bool condition, const QString &message) {
    if (!condition) throw std::runtime_error(message.toStdString());
}
struct Reader {
    std::atomic_bool *cancel;
    QCryptographicHash signature{QCryptographicHash::Sha256};
    void tick() const { require(!cancel || !cancel->load(), QStringLiteral("参考评价已取消")); }
    QString hashFile(const QString &path, QByteArray *contents = nullptr, qint64 limit = 0) {
        tick(); QFile file(path);
        require(file.open(QIODevice::ReadOnly), QStringLiteral("无法读取证据文件：%1").arg(path));
        require(!limit || file.size() <= limit, QStringLiteral("证据文件超过大小限制：%1").arg(path));
        QCryptographicHash hash(QCryptographicHash::Sha256);
        while (!file.atEnd()) {
            tick(); const auto block = file.read(65536);
            require(!block.isEmpty() || file.error() == QFile::NoError, QStringLiteral("读取证据失败：%1").arg(path));
            hash.addData(block); if (contents) contents->append(block);
        }
        const auto digest = hash.result(); signature.addData(digest);
        return QString::fromLatin1(digest.toHex());
    }
    QJsonObject json(const QString &path, qint64 limit, QString *digest = nullptr) {
        QByteArray bytes; const auto hash = hashFile(path, &bytes, limit);
        if (digest) *digest = hash;
        QJsonParseError error;
        const auto document = QJsonDocument::fromJson(bytes, &error);
        require(error.error == QJsonParseError::NoError && document.isObject(),
            QStringLiteral("证据 JSON 格式无效：%1（%2）").arg(path, error.errorString()));
        return document.object();
    }
};
QString pathOf(const QString &manifest, const QJsonObject &object, const char *key) {
    const auto path = object.value(QLatin1String(key)).toString();
    require(!path.isEmpty(), QStringLiteral("证据缺少文件路径：%1").arg(QLatin1String(key)));
    return QFileInfo(QDir(QFileInfo(manifest).absolutePath()).absoluteFilePath(path)).absoluteFilePath();
}
bool coordinate(const QPointF &p) {
    return std::isfinite(p.x()) && std::isfinite(p.y()) && p.x() >= -180 && p.x() <= 180 && p.y() >= -90 && p.y() <= 90;
}
QPointF point(const QJsonValue &value) {
    const auto a = value.toArray();
    require(a.size() >= 2 && a[0].isDouble() && a[1].isDouble(), QStringLiteral("GeoJSON 坐标必须为经度、纬度"));
    const QPointF p(a[0].toDouble(), a[1].toDouble());
    require(coordinate(p), QStringLiteral("GeoJSON 经纬度无效")); return p;
}
double parameter(const QJsonObject &o, const char *key, double fallback) {
    const auto v = o.value(QLatin1String(key));
    require(v.isUndefined() || v.isDouble(), QStringLiteral("证据参数必须为数字：%1").arg(QLatin1String(key)));
    const double result = v.toDouble(fallback);
    require(std::isfinite(result), QStringLiteral("证据数值无效")); return result;
}
struct Segment { QPointF a, b; double length; };
double dot(const QPointF &a, const QPointF &b) { return a.x() * b.x() + a.y() * b.y(); }
double norm(const QPointF &a) { return std::hypot(a.x(), a.y()); }
struct Region {
    double west, south, east, north, cx, cy;
    explicit Region(const QJsonArray &a) {
        require(a.size() == 4, QStringLiteral("coverage 必须为 [西,南,东,北]"));
        for (const auto &n : a) require(n.isDouble() && std::isfinite(n.toDouble()), QStringLiteral("coverage 数值无效"));
        west=a[0].toDouble(); south=a[1].toDouble(); east=a[2].toDouble(); north=a[3].toDouble();
        require(west >= -180 && east <= 180 && south >= -75 && north <= 75 && west < east && south < north
            && east-west <= 1 && north-south <= 1, QStringLiteral("离线道路评价目前限定纬度 ±75°、经纬跨度各不超过 1°的局部区域"));
        cx=(west+east)*.5; cy=(south+north)*.5;
    }
    // Local equirectangular spherical metric, explicitly reported as approximate.
    QPointF project(const QPointF &p) const {
        return {(p.x()-cx)*pi/180*radius*std::cos(cy*pi/180), (p.y()-cy)*pi/180*radius};
    }
    bool clip(QPointF &a, QPointF &b) const {
        double lo=0, hi=1; const auto d=b-a;
        const double ps[]{-d.x(), d.x(), -d.y(), d.y()};
        const double qs[]{a.x()-west, east-a.x(), a.y()-south, north-a.y()};
        for (int i=0;i<4;++i) {
            if (ps[i]==0) { if(qs[i]<0) return false; }
            else { const double t=qs[i]/ps[i]; if(ps[i]<0) lo=std::max(lo,t); else hi=std::min(hi,t); }
        }
        if(lo>=hi) return false; b=a+d*hi; a+=d*lo; return true;
    }
};
void appendSegment(QVector<Segment> &segments, QPointF a, QPointF b, const Region &region) {
    if (!region.clip(a,b)) return;
    a=region.project(a); b=region.project(b); const double length=norm(b-a);
    if (length <= .000001) return;
    const int count=int(std::ceil(length/100)); // Bound grid insertion work for long segments.
    require(segments.size()+count <= 1000000, QStringLiteral("评价区域线段过多，请缩小区域"));
    for(int i=0;i<count;++i) segments.append({a+(b-a)*(double(i)/count), a+(b-a)*(double(i+1)/count), length/count});
}
class SegmentIndex {
    const QVector<Segment> &segments;
    QHash<quint64,QVector<int>> grid;
    double tolerance;
    Reader &reader;
    mutable qint64 comparisons = 0;
    static quint64 key(int x,int y) { return (quint64(quint32(x))<<32)|quint32(y); }
public:
    SegmentIndex(const QVector<Segment> &s,double t,Reader &r):segments(s),tolerance(t),reader(r) {
        for(int i=0;i<s.size();++i) {
            if((i&1023)==0) reader.tick(); const auto &e=s[i];
            const int x0=int(std::floor((std::min(e.a.x(),e.b.x())-t)/100));
            const int x1=int(std::floor((std::max(e.a.x(),e.b.x())+t)/100));
            const int y0=int(std::floor((std::min(e.a.y(),e.b.y())-t)/100));
            const int y1=int(std::floor((std::max(e.a.y(),e.b.y())+t)/100));
            for(int x=x0;x<=x1;++x) for(int y=y0;y<=y1;++y) grid[key(x,y)].append(i);
        }
    }
    double distance(const QPointF &p,const QPointF &direction) const {
        double best=std::numeric_limits<double>::infinity();
        const auto candidates=grid.constFind(key(int(std::floor(p.x()/100)),int(std::floor(p.y()/100))));
        if(candidates==grid.constEnd()) return best;
        for(int i:*candidates) {
            if ((++comparisons & 1023) == 0) reader.tick();
            require(comparisons <= 50000000, QStringLiteral("道路匹配工作量超出限制，请缩小评价区域"));
            const auto &s=segments[i]; const auto d=s.b-s.a;
            if(std::abs(dot(d,direction)) < .8660254037844386*s.length*norm(direction)) continue;
            const double t=std::clamp(dot(p-s.a,d)/dot(d,d),0.0,1.0);
            const double distance=norm(p-(s.a+d*t));
            if(distance <= tolerance) best=std::min(best,distance);
        }
        return best;
    }
};
struct Match { double length=0,matched=0,weightedDistance=0; qint64 samples=0; };
Match compare(const QVector<Segment> &segments,const SegmentIndex &index,double step,Reader &reader) {
    Match result;
    qint64 plannedSamples = 0;
    for (const auto &s : segments) plannedSamples += qint64(std::ceil(s.length / step));
    require(plannedSamples <= 2000000, QStringLiteral("道路采样超过 200 万点，请缩小评价区域"));
    for(const auto &s:segments) {
        reader.tick(); const int count=int(std::ceil(s.length/step));
        result.length+=s.length;
        for(int i=0;i<count;++i) {
            if((i&1023)==0) reader.tick();
            const double distance=index.distance(s.a+(s.b-s.a)*((i+.5)/count),s.b-s.a);
            if(std::isfinite(distance)) { result.matched+=s.length/count; result.weightedDistance+=distance*s.length/count; }
            ++result.samples;
        }
    }
    return result;
}
QJsonObject roads(const OsmData &data,const QString &manifest,const QJsonObject &config,Reader &reader) {
    require(!config.value("source").toString().trimmed().isEmpty(),QStringLiteral("道路参照必须填写 source"));
    const auto date=QDateTime::fromString(config.value("observedAt").toString(),Qt::ISODate);
    require(date.isValid() && date.timeSpec()!=Qt::LocalTime,QStringLiteral("道路参照 observedAt 需为带时区的有效 ISO 时间"));
    require(config.value("independent").isBool(),QStringLiteral("需声明道路参照 independent（独立来源）"));
    require(config.value("crs").toString()==QLatin1String("EPSG:4326"),QStringLiteral("道路参照目前要求 EPSG:4326"));
    Region region(config.value("coverage").toArray());
    const double tolerance=parameter(config,"toleranceMeters",20), step=parameter(config,"sampleStepMeters",5);
    require(tolerance>=2 && tolerance<=100 && step>=1 && step<=10 && step<=tolerance/2,
        QStringLiteral("容差需为 2–100 米，采样步长 1–10 米且不超过容差一半"));
    const auto path=pathOf(manifest,config,"path"); QString digest;
    const auto json=reader.json(path,32*1024*1024,&digest);
    require(json.value("type").toString()==QLatin1String("FeatureCollection") && json.value("features").isArray()
        && !json.contains("crs"),QStringLiteral("道路参照需为无旧式 crs 字段的 GeoJSON FeatureCollection"));
    QVector<Segment> reference, osm;
    for(const auto &value:json.value("features").toArray()) {
        reader.tick(); const auto feature=value.toObject(); const auto g=feature.value("geometry").toObject();
        require(feature.value("type").toString()==QLatin1String("Feature"),QStringLiteral("道路参照包含无效 Feature"));
        const auto type=g.value("type").toString();
        require(type==QLatin1String("LineString") || type==QLatin1String("MultiLineString"),QStringLiteral("道路参照仅支持 LineString/MultiLineString"));
        QJsonArray lines=type==QLatin1String("LineString") ? QJsonArray{g.value("coordinates")} : g.value("coordinates").toArray();
        require(!lines.isEmpty(),QStringLiteral("道路参照几何为空"));
        for(const auto &line:lines) {
            const auto coordinates=line.toArray(); require(coordinates.size()>=2,QStringLiteral("参照路径至少需要两个坐标"));
            auto a=point(coordinates[0]);
            for(int i=1;i<coordinates.size();++i) { if ((i & 1023) == 0) reader.tick(); auto b=point(coordinates[i]);
                require(std::abs(b.x()-a.x())<=180,QStringLiteral("局部评价不支持跨日期变更线"));
                appendSegment(reference,a,b,region); a=b;
            }
        }
    }
    qint64 missing=0;
    for(const auto &way:data.ways) {
        reader.tick(); bool highway=false;
        for(const auto &tag:way.tags) if(tag.key==QLatin1String("highway") && !tag.value.trimmed().isEmpty() && tag.value!=QLatin1String("no")) highway=true;
        if(!highway) continue;
        for(int i=1;i<way.nodeIds.size();++i) {
            if ((i & 1023) == 0) reader.tick();
            const auto a=data.nodes.constFind(way.nodeIds[i-1]), b=data.nodes.constFind(way.nodeIds[i]);
            if(a==data.nodes.constEnd() || b==data.nodes.constEnd()) { ++missing; continue; }
            const QPointF p(a->lon,a->lat),q(b->lon,b->lat);
            if(coordinate(p) && coordinate(q) && std::abs(p.x()-q.x())<=180) appendSegment(osm,p,q,region);
        }
    }
    const SegmentIndex osmIndex(osm,tolerance,reader), refIndex(reference,tolerance,reader);
    const auto recall=compare(reference,osmIndex,step,reader), precision=compare(osm,refIndex,step,reader);
    const auto percent=[](double numerator,double denominator)->QJsonValue { return denominator>0 ? QJsonValue(100*std::clamp(numerator/denominator,0.0,1.0)) : QJsonValue(); };
    return {{"status",recall.length>0?"evaluated":"not-assessed"},{"source",config.value("source")},
        {"observedAt",date.toUTC().toString(Qt::ISODate)},{"crs","EPSG:4326"},{"coverage",config.value("coverage")},
        {"independentDeclared",config.value("independent")},{"independenceAudited",false},
        {"referenceFilePath",path},{"fileSha256",digest},
        {"toleranceMeters",tolerance},{"sampleStepMeters",step},{"directionToleranceDegrees",30},
        {"metricModel","local-spherical-equirectangular-approximation"},
        {"referenceLengthMeters",recall.length},{"osmLengthMeters",precision.length},
        {"referenceCoveragePercent",percent(recall.matched,recall.length)},
        {"osmAgreementPercent",recall.length>0?percent(precision.matched,precision.length):QJsonValue()},
        {"matchedOsmMeanDistanceMeters",precision.matched>0?QJsonValue(precision.weightedDistance/precision.matched):QJsonValue()},
        {"referenceSamples",recall.samples},{"osmSamples",precision.samples},{"incompleteOsmSegments",missing},
        {"limitations",QStringLiteral("局部线段中点采样估计；距离为球面局部投影近似。长度按输入线段累计，重叠参照需预先去重。仅比较声明覆盖区和所给道路类型，未匹配不等于原始错误。独立性为用户声明，属性真实性及参照本身未审核；不替代全量四维规则总分。")}};
}

QJsonObject extraction(const OsmData &data,const QString &manifest,const QJsonObject &config,Reader &reader) {
    require(config.value("crs").toString()==QLatin1String("EPSG:4326"),QStringLiteral("提取边界目前要求显式声明 EPSG:4326"));
    const auto inputTime=QDateTime::fromString(config.value("inputSnapshotUtc").toString(),Qt::ISODate);
    const auto parentTime=QDateTime::fromString(config.value("upstreamSnapshotUtc").toString(),Qt::ISODate);
    require(inputTime.isValid() && parentTime.isValid() && inputTime.timeSpec()!=Qt::LocalTime
        && parentTime.timeSpec()!=Qt::LocalTime,QStringLiteral("提取核对需声明带时区的输入和上游快照时间"));
    require(!config.value("source").toString().trimmed().isEmpty(),QStringLiteral("提取核对需填写 source"));
    const QString strategy=config.value("strategy").toString();
    require(strategy==QLatin1String("simple") || strategy==QLatin1String("complete_ways")
        || strategy==QLatin1String("smart") || strategy==QLatin1String("unknown"),QStringLiteral("提取策略无效"));
    QString boundaryHash;
    auto boundary=reader.json(pathOf(manifest,config,"boundaryPath"),4*1024*1024,&boundaryHash);
    require(!boundary.contains("crs"),QStringLiteral("边界不支持旧式 crs 字段"));
    if(boundary.value("type").toString()==QLatin1String("Feature")) boundary=boundary.value("geometry").toObject();
    require(!boundary.contains("crs"),QStringLiteral("边界不支持旧式 crs 字段"));
    require(boundary.value("type").toString()==QLatin1String("Polygon") || boundary.value("type").toString()==QLatin1String("MultiPolygon"),
        QStringLiteral("提取边界需为 GeoJSON Polygon/MultiPolygon（支持孔洞）"));
    const QJsonArray polygons = boundary.value("type").toString()==QLatin1String("Polygon")
        ? QJsonArray{boundary.value("coordinates")} : boundary.value("coordinates").toArray();
    require(!polygons.isEmpty(),QStringLiteral("边界几何不能为空"));
    for (const auto &polygon : polygons) {
        require(polygon.isArray() && !polygon.toArray().isEmpty(),QStringLiteral("边界缺少环"));
        for (const auto &ring : polygon.toArray()) {
            require(ring.isArray() && ring.toArray().size()>=4,QStringLiteral("边界环至少需要四个坐标"));
            const auto coordinates=ring.toArray();
            auto previous=point(coordinates.first());
            for (const auto &value : coordinates) {
                reader.tick(); const auto current=point(value);
                require(std::abs(current.x()-previous.x())<=180,QStringLiteral("边界不能跨日期变更线"));
                previous=current;
            }
            require(point(coordinates.first())==point(coordinates.last()),QStringLiteral("边界环未闭合"));
        }
    }
    // GEOS validates rings and supports holes; stub builds must not infer outside locations.
    QString geometryError;
    const auto geometry=core::Geometry::fromGeoJson(QString::fromUtf8(QJsonDocument(boundary).toJson()),&geometryError);
    require(!geometry.isNull() && geometry.isValid(),QStringLiteral("提取边界无效或此构建未启用 GEOS：%1").arg(geometryError));
    const auto extent=geometry.boundingBox();
    require(extent.left()>=-180 && extent.right()<=180 && extent.top()>=-90 && extent.bottom()<=90
        && extent.width()<=180,QStringLiteral("提取边界需使用 EPSG:4326，暂不支持跨日期变更线"));
    const auto parentPath=pathOf(manifest,config,"upstreamPath");
    QSet<qint64> wantedNodes,wantedWays,wantedRelations;
    QHash<qint64,qint64> nodeReferences;
    qint64 missing=0;
    for(const auto &way:data.ways) { reader.tick(); for(qint64 id:way.nodeIds) if(!data.nodes.contains(id)) { wantedNodes.insert(id); ++nodeReferences[id]; ++missing; } }
    for(const auto &r:data.relations) { reader.tick(); for(const auto &m:r.members) {
        if(m.type==Type::Node && !data.nodes.contains(m.ref)) { wantedNodes.insert(m.ref); ++nodeReferences[m.ref]; ++missing; }
        else if(m.type==Type::Way && !data.ways.contains(m.ref)) { wantedWays.insert(m.ref); ++missing; }
        else if(m.type==Type::Relation && !data.relations.contains(m.ref)) { wantedRelations.insert(m.ref); ++missing; }
    } }
    OsmData parent;
    parent.retainElement=[&](Type type,qint64 id) { return type==Type::Node?wantedNodes.contains(id):type==Type::Way?wantedWays.contains(id):wantedRelations.contains(id); };
    const QFileInfo before(parentPath);
    const auto parentHash=reader.hashFile(parentPath);
    QFile file(parentPath); require(file.open(QIODevice::ReadOnly),QStringLiteral("无法读取上游数据"));
    bool loaded=false; QString error;
    if(QFileInfo(parentPath).suffix().compare(QLatin1String("osmx"),Qt::CaseInsensitive)==0)
        loaded=io::OsmBinaryReader().read(file,parent,&error,{},reader.cancel);
    else {
        auto parser=OsmParser::createForPath(parentPath); require(bool(parser),QStringLiteral("上游支持 OSM XML/PBF/OSMX"));
        loaded=parser->parse(file,parent,&error,{},reader.cancel);
    }
    require(loaded,QStringLiteral("读取上游数据失败：%1").arg(error));
    const QFileInfo after(parentPath);
    require(before.size()==after.size() && before.lastModified()==after.lastModified(),
        QStringLiteral("上游文件在核对过程中发生变化，请重试"));
    qint64 outside=0, explained=0, located=0;
    for(const auto &n:parent.nodes) {
        reader.tick(); if(!coordinate({n.lon,n.lat})) continue;
        ++located;
        const auto p=core::Geometry::fromWkt(QStringLiteral("POINT (%1 %2)").arg(n.lon,0,'g',17).arg(n.lat,0,'g',17));
        require(!p.isNull(),QStringLiteral("无法构造上游位置"));
        if(!geometry.intersects(p)) { outside+=nodeReferences.value(n.id);
            if(strategy==QLatin1String("simple") && inputTime==parentTime) explained+=nodeReferences.value(n.id);
        }
    }
    return {{"status","evaluated"},{"source",config.value("source")},{"strategy",strategy},
        {"inputSnapshotUtc",inputTime.toUTC().toString(Qt::ISODate)},{"upstreamSnapshotUtc",parentTime.toUTC().toString(Qt::ISODate)},
        {"snapshotMatchDeclared",inputTime==parentTime},{"snapshotIndependentlyVerified",false},
        {"boundaryPath",pathOf(manifest,config,"boundaryPath")},{"upstreamPath",parentPath},
        {"boundarySha256",boundaryHash},{"upstreamSha256",parentHash},{"missingReferenceOccurrences",missing},
        {"uniqueMissingNodes",wantedNodes.size()},{"uniqueMissingWays",wantedWays.size()},{"uniqueMissingRelations",wantedRelations.size()},
        {"uniqueTargetsFoundUpstream",qint64(parent.nodes.size())+parent.ways.size()+parent.relations.size()},
        {"locatedUpstreamNodes",located},{"outsideBoundaryOccurrences",outside},
        {"explainableByDeclaredSimpleExtraction",explained},{"unresolvedOccurrences",missing-explained},
        {"limitations",QStringLiteral("快照时间与边界来源由用户声明，未独立核验。仅在声明同一快照且 simple 策略时将边界外节点引用列为可由裁剪规则解释；其余保持未知，不自动恢复分数。缺失路径/关系仅核对上游存在性，不推断空间归因。原始缺失数量保留。")}};
}
}

QJsonObject evaluateQualityEvidence(const OsmData &data,const QString &path,std::atomic_bool *cancel,QString *error) {
    if(error) error->clear();
    if(path.isEmpty()) return {};
    try {
        Reader reader{cancel}; QString hash;
        const auto manifest=reader.json(path,1024*1024,&hash);
        require(manifest.value("format").toString()==QLatin1String("osm-quality-evidence")
            && manifest.value("version").isDouble() && manifest.value("version").toDouble()==1,
            QStringLiteral("证据清单需为 osm-quality-evidence，版本 1"));
        require(manifest.contains("roadReference") || manifest.contains("extraction"),QStringLiteral("证据清单没有评价内容"));
        QJsonObject result{{"algorithmVersion","offline-evidence-1"},{"manifestPath",QFileInfo(path).absoluteFilePath()},
            {"manifestSha256",hash},{"affectsRuleTotal",false}};
        if(manifest.contains("roadReference")) result.insert("roadComparison",roads(data,path,manifest.value("roadReference").toObject(),reader));
        if(manifest.contains("extraction")) result.insert("extraction",extraction(data,path,manifest.value("extraction").toObject(),reader));
        result.insert("fingerprint",QString::fromLatin1(reader.signature.result().toHex())); reader.tick(); return result;
    } catch(const std::exception &e) { if(error) *error=QString::fromUtf8(e.what()); return {}; }
}

QString qualityEvidenceSummary(const QJsonObject &evidence) {
    if(evidence.isEmpty()) return QStringLiteral("外部参照与提取证据：未配置，未评估。");
    QStringList lines;
    const auto roads=evidence.value("roadComparison").toObject();
    const auto number=[](const QJsonValue &v) { return v.isDouble()?QString::number(v.toDouble(),'f',2):QStringLiteral("N/A"); };
    if(!roads.isEmpty()) lines << QStringLiteral("道路外部比较：参照覆盖 %1%，OSM 一致覆盖 %2%，已匹配道路平均偏差约 %3 米。来源：%4；观测时间：%5；独立来源声明：%6（未审核）。")
        .arg(number(roads.value("referenceCoveragePercent")),number(roads.value("osmAgreementPercent")),number(roads.value("matchedOsmMeanDistanceMeters")),roads.value("source").toString(),roads.value("observedAt").toString(),roads.value("independentDeclared").toBool()?QStringLiteral("是"):QStringLiteral("否")) << roads.value("limitations").toString();
    const auto extraction=evidence.value("extraction").toObject();
    if(!extraction.isEmpty()) lines << QStringLiteral("缺失引用证据：原始 %1 次，边界外节点引用 %2 次，可由声明 simple 提取规则解释 %3 次，原因未知 %4 次。")
        .arg(extraction.value("missingReferenceOccurrences").toInteger()).arg(extraction.value("outsideBoundaryOccurrences").toInteger())
        .arg(extraction.value("explainableByDeclaredSimpleExtraction").toInteger()).arg(extraction.value("unresolvedOccurrences").toInteger())
        << QStringLiteral("提取来源：%1；策略：%2；声明输入快照：%3；声明上游快照：%4。")
            .arg(extraction.value("source").toString(),extraction.value("strategy").toString(),
                extraction.value("inputSnapshotUtc").toString(),extraction.value("upstreamSnapshotUtc").toString())
        << extraction.value("limitations").toString();
    lines << QStringLiteral("外部评价指纹：%1；详细来源、覆盖范围、参数及各文件 SHA-256 见 JSON 报告 externalEvidence。")
        .arg(evidence.value("fingerprint").toString());
    return lines.join(QLatin1Char('\n'));
}
}
