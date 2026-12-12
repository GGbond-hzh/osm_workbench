#include "spatialexport.h"
#include "spatialstore.h"
#include "data/geometry/CrsCatalog.h"
#include "data/geometry/Geometry.h"
#include <QElapsedTimer>
#include <QFileInfo>
#include <QSaveFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QPointF>
#include <QSet>
#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace osm::io {
namespace {
using Ring = QVector<QPointF>;
using Parts = QVector<QVector<qint64>>;
void fail(const QString &msg) { throw std::runtime_error(msg.toUtf8().constData()); }
QString tag(const QVector<Tag> &tags, const QString &key) {
    for (const auto &item : tags) if (item.key == key) return item.value;
    return {};
}
QJsonArray xy(QPointF p) { return {p.x(), p.y()}; }
QJsonArray positions(const Ring &ring) {
    QJsonArray array;
    for (auto point : ring) array.append(xy(point));
    return array;
}
double signedArea(const Ring &r) {
    double sum = 0;
    for (qsizetype i = 1; i < r.size(); ++i)
        sum += (r[i-1].x() - r.first().x()) * (r[i].y() - r.first().y())
             - (r[i].x() - r.first().x()) * (r[i-1].y() - r.first().y());
    return sum / 2;
}
bool inside(QPointF p, const Ring &r) {
    bool hit = false;
    for (qsizetype i=1; i<r.size(); ++i) {
        const auto a=r[i-1], b=r[i];
        if ((a.y()>p.y()) != (b.y()>p.y()) && p.x() < a.x()+(p.y()-a.y())*(b.x()-a.x())/(b.y()-a.y()))
            hit=!hit;
    }
    return hit;
}
bool isArea(const Way &way) {
    const auto &t = way.tags;
    if (way.nodeIds.size()<4 || way.nodeIds.first()!=way.nodeIds.last() || tag(t,"area")=="no") return false;
    if (tag(t,"area")=="yes") return true;
    if (!tag(t,"highway").isEmpty() || tag(t,"junction")=="roundabout" || !tag(t,"barrier").isEmpty()) return false;
    for (const auto &key : {"building","landuse","amenity","leisure","shop","tourism"})
        if (!tag(t,key).isEmpty() && tag(t,key)!="no") return true;
    return QStringList{"water","wood","wetland","scrub","grassland","beach"}.contains(tag(t,"natural"));
}
core::CrsPoint targetPoint(QPointF point, int srid)
{
    core::CrsPoint projected{point.x(), point.y()};
    if (srid == 3857) {
        static const auto *mercator = core::findCrs("EPSG:3857");
        bool clamped = false;
        if (!core::toCrs(*mercator, {point.x(), point.y()}, &projected, &clamped) || clamped)
            fail("坐标超出 Web Mercator 可表示的范围");
    }
    return projected;
}

QString wktCoordinates(const QJsonArray &a, int srid) {
    if (a.first().isDouble()) {
        const auto point = targetPoint(QPointF(a[0].toDouble(), a[1].toDouble()), srid);
        return QString::number(point.x,'g',17)+" "+QString::number(point.y,'g',17);
    }
    QStringList parts;
    for(const auto &v:a) parts.append(wktCoordinates(v.toArray(),srid));
    return "("+parts.join(',')+")";
}
QString memberType(RelationMember::Type type) {
    if (type==RelationMember::Type::Node) return "node";
    if (type==RelationMember::Type::Way) return "way";
    return "relation";
}
Parts stitch(const Parts &parts) {
    QMultiHash<qint64,qsizetype> ends;
    for (qsizetype i=0;i<parts.size();++i) {
        if (parts[i].size()<2) return {};
        ends.insert(parts[i].first(),i);
        if (parts[i].last()!=parts[i].first()) ends.insert(parts[i].last(),i);
    }
    QSet<qsizetype> used;
    Parts joined;
    for (qsizetype i=0;i<parts.size();++i) {
        if (used.contains(i)) continue;
        auto ids=parts[i]; used.insert(i);
        while(ids.last()!=ids.first()) {
            qsizetype next=-1;
            for (auto k:ends.values(ids.last())) if (!used.contains(k)) {
                if (next!=-1) return {};
                next=k;
            }
            if (next==-1) return {};
            auto part=parts[next]; used.insert(next);
            if (part.first()!=ids.last()) std::reverse(part.begin(),part.end());
            for (qsizetype j=1;j<part.size();++j) ids.append(part[j]);
        }
        joined.append(ids);
    }
    return joined;
}
}

struct SpatialExport::State {
    SpatialTarget target;
    std::atomic_bool *cancel;
    SpatialCounts count;
    std::unique_ptr<SpatialStore> db;
    std::unique_ptr<QSaveFile> json;
    QJsonArray issueExamples;
    qint64 key=0, sourceId=0;
    bool first=true;
    bool profileRows = false;
    QElapsedTimer rowTimer;
    qint64 rowWriteNs = 0;

    void row(const QString &table, const QVariantList &values) {
        if (profileRows) rowTimer.start();
        db->row(table, values);
        if (profileRows) rowWriteNs += rowTimer.nsecsElapsed();
    }
    QVariantList featureAttributes(const QString &type, qint64 id, const QJsonObject &tags) const {
        const auto attr = [&](const QString &k) -> QVariant {
            return tags.contains(k) ? QVariant(tags[k].toString()) : QVariant();
        };
        return {key, sourceId, type, id, attr("name"), attr("highway"), attr("building"),
                tags.isEmpty() ? QStringLiteral("{}")
                               : QString::fromUtf8(QJsonDocument(tags).toJson(QJsonDocument::Compact))};
    }
    void point(qint64 id, const QJsonObject &tags, QPointF p) {
        if (target.kind != SpatialTarget::Spatialite) {
            feature("node", id, tags, "Point", xy(p));
            return;
        }
        ++count.points;
        const auto xy = targetPoint(p, target.srid);
        auto values = featureAttributes("node", id, tags);
        values.append(xy.x);
        values.append(xy.y);
        row("points", values);
    }
    void check() const { if(cancel && cancel->load()) fail("导出已取消"); }
    void write(const QByteArray &bytes) {
        if (json->write(bytes)!=bytes.size()) fail(json->errorString());
    }
    void issue(QString type,qint64 id,const QString &reason) {
        ++count.issues;
        if(db) row("export_issues",{sourceId,type,id,reason});
        if(issueExamples.size()<100) issueExamples.append(QJsonObject{{"source",sourceId},{"type",type},{"id",QString::number(id)},{"reason",reason}});
    }
    QJsonObject object(QString type, qint64 id, const QVector<Tag> &tags, qint64 timestamp,
                       const QPointF *nodeCoordinates = nullptr) {
        ++key;
        QJsonObject props;
        if (db) {
            QVariantList values{key, sourceId, type, id,
                                timestamp == kUnknownTimestamp ? QVariant() : QVariant(timestamp)};
            if (target.kind == SpatialTarget::Spatialite) {
                values.append(nodeCoordinates ? QVariant(nodeCoordinates->x()) : QVariant());
                values.append(nodeCoordinates ? QVariant(nodeCoordinates->y()) : QVariant());
            }
            row("objects", values);
        }
        for (const auto &t:tags) {
            props.insert(t.key,t.value);
            if(db) row("object_tags",{key,t.key,t.value});
        }
        return props;
    }
    bool feature(const QString &type,qint64 id,const QJsonObject &tags,const QString &geomType,const QJsonArray &coords) {
        if (geomType == "MultiPolygon") {
#ifdef OSM_WB_HAVE_GEOS
            const auto geometry = core::Geometry::fromWkt("MULTIPOLYGON" + wktCoordinates(coords,4326));
            if (!geometry.isValid()) {
                issue(type,id,"多面几何未通过 GEOS 有效性检查");
                return false;
            }
#else
            fail("导出面要素需要启用 GEOS 几何校验");
#endif
        }
        QString table;
        if(geomType=="Point") {++count.points;table="points";}
        else if(geomType=="LineString") {++count.lines;table="lines";}
        else {++count.areas;table="areas";}
        if(db) {
            auto values = featureAttributes(type, id, tags);
            values.append(geomType.toUpper() + (geomType == "Point"
                ? "(" + wktCoordinates(coords,target.srid) + ")" : wktCoordinates(coords,target.srid)));
            row(table, values);
        } else {
            const QJsonObject geometry{{"type",geomType},{"coordinates",coords}};
            QJsonObject f{{"type","Feature"},{"id",QString("%1/%2/%3").arg(sourceId).arg(type).arg(id)},
                {"source_id",sourceId},{"osm_type",type},{"osm_id",QString::number(id)},{"properties",tags},{"geometry",geometry}};
            if(!first) write(","); first=false;
            write(QJsonDocument(f).toJson(QJsonDocument::Compact));
        }
        return true;
    }
    QJsonArray sources;
};

SpatialExport::SpatialExport(SpatialTarget target,std::atomic_bool *cancel,bool profileRows):state(std::make_unique<State>()) {
    if (target.srid != 4326 && (target.kind == SpatialTarget::GeoJson || target.srid != 3857))
        fail("不支持此目标坐标系");
    state->target=target; state->cancel=cancel; state->profileRows=profileRows;
    if(target.kind==SpatialTarget::GeoJson) {
        state->json=std::make_unique<QSaveFile>(target.path);
        if(!state->json->open(QIODevice::WriteOnly)) fail(state->json->errorString());
        state->write("{\"type\":\"FeatureCollection\",\"features\":[");
    } else state->db=openSpatialStore(target,cancel);
}
SpatialExport::~SpatialExport()=default;
void SpatialExport::addLayer(const QString &source,const OsmData &data,const QString &crs,std::function<void(double)> progress) {
    auto &s=*state; s.check(); ++s.sourceId;
    const auto *spec=core::findCrs(crs);
    if (!spec) fail("无法识别输入坐标系："+crs);
    if(s.db) s.row("sources",{s.sourceId,source,crs});
    s.sources.append(QJsonObject{{"id",s.sourceId},{"source",source},{"crs",crs}});
    auto point=[&](const Node &node,QPointF &p) {
        core::LonLat ll{node.lon,node.lat};
        if(crs!="EPSG:4326" && !core::fromCrs(*spec,{node.lon,node.lat},&ll)) return false;
        p={ll.lon,ll.lat};
        return std::isfinite(ll.lon)&&std::isfinite(ll.lat)&&std::abs(ll.lon)<=180&&std::abs(ll.lat)<=90;
    };
    auto coordinates=[&](const QVector<qint64> &ids,Ring &ring) {
        for(auto id:ids) {
            auto n=data.nodes.constFind(id); QPointF p;
            if(n==data.nodes.cend() || !point(n.value(),p)) return false;
            ring.append(p);
        }
        return true;
    };
    qint64 visited=0,total=data.nodes.size()+data.ways.size()+data.relations.size();
    auto tick=[&] {s.check(); if(progress && (++visited%8192==0)) progress(double(visited)/std::max<qint64>(1,total));};
    for(const Node &n:data.nodes) {
        tick();
        QPointF location;
        const bool valid = point(n, location);
        const auto tags = s.object("node", n.id, n.tags, n.timestampMs, valid ? &location : nullptr);
        if (!valid)
            s.issue("node", n.id, "无效坐标");
        else if (s.target.kind != SpatialTarget::Spatialite || !tags.isEmpty())
            s.point(n.id, tags, location);
    }
    QSet<qint64> boundaryWays;
    for(const Relation &r:data.relations) {
        tick(); ++s.count.relations;
        auto tags=s.object("relation",r.id,r.tags,r.timestampMs);
        Parts outer,inner;
        const bool area=tags.value("type")=="multipolygon" || tags.value("type")=="boundary";
        bool valid=true;
        for(qsizetype i=0;i<r.members.size();++i) {
            const auto &m=r.members[i]; const auto mt=memberType(m.type);
            if(s.db) s.row("relation_members",{s.key,i,mt,m.ref,m.role});
            bool found=mt=="node"?data.nodes.contains(m.ref):mt=="way"?data.ways.contains(m.ref):data.relations.contains(m.ref);
            if(!found) s.issue("relation",r.id,QString("缺失成员 %1/%2").arg(mt).arg(m.ref));
            if(!area || !(m.role.isEmpty() || m.role=="outer" || m.role=="inner")) continue;
            if(!found || mt!="way") {valid=false;continue;}
            (m.role=="inner"?inner:outer).append(data.ways.constFind(m.ref)->nodeIds);
        }
        if(!area) {if(!s.db) s.issue("relation",r.id,"关系无可表达的面几何");continue;}
        auto rings=[&](const Parts &parts,bool holes) {
            QVector<Ring> out; auto joined=stitch(parts);
            if(!parts.isEmpty() && joined.isEmpty()) valid=false;
            for(const auto &ids:joined) {
                Ring r; if(ids.size()<4 || !coordinates(ids,r) || signedArea(r)==0) {valid=false;break;}
                if((signedArea(r)>0)==holes) std::reverse(r.begin(),r.end());
                out.append(r);
            }
            return out;
        };
        auto shells=rings(outer,false), holes=rings(inner,true);
        QVector<QJsonArray> polygons;
        for(const auto &shell:shells) {
            QJsonArray polygon;
            polygon.append(positions(shell));
            polygons.append(polygon);
        }
        for(const auto &hole:holes) {
            qsizetype owner=-1; double smallest=std::numeric_limits<double>::max();
            for(qsizetype k=0;k<shells.size();++k) {
                double a=std::abs(signedArea(shells[k]));
                if(a<smallest && std::all_of(hole.begin(),hole.end(),[&](QPointF pt){return inside(pt,shells[k]);})) {owner=k;smallest=a;}
            }
            if(owner<0) valid=false; else polygons[owner].append(positions(hole));
        }
        if(!valid || polygons.isEmpty()) {s.issue("relation",r.id,"多面边界不完整或孔洞归属不明");continue;}
        QJsonArray multi; for(auto poly:polygons) multi.append(poly);
        if (!s.feature("relation",r.id,tags,"MultiPolygon",multi)) continue;
        for(const auto &m:r.members) if(m.type==RelationMember::Type::Way && (m.role.isEmpty()||m.role=="outer"||m.role=="inner")) boundaryWays.insert(m.ref);
    }
    for(const Way &w:data.ways) {
        tick(); auto tags=s.object("way",w.id,w.tags,w.timestampMs);
        for(qsizetype i=0;i<w.nodeIds.size();++i) {
            if(s.db) s.row("way_nodes",{s.key,i,w.nodeIds[i]});
            if(!data.nodes.contains(w.nodeIds[i])) s.issue("way",w.id,"缺失节点 "+QString::number(w.nodeIds[i]));
        }
        if(boundaryWays.contains(w.id) && tags.isEmpty()) continue;
        Ring route;
        if(w.nodeIds.size()<2 || !coordinates(w.nodeIds,route)) {s.issue("way",w.id,"无完整路径几何");continue;}
        if(isArea(w)) {
            const double a=signedArea(route);
            if(!a) {s.issue("way",w.id,"面环为零面积");continue;}
            if(a<0) std::reverse(route.begin(),route.end());
            QJsonArray polygon, multi;
            polygon.append(positions(route));
            multi.append(polygon);
            s.feature("way",w.id,tags,"MultiPolygon",multi);
        } else s.feature("way",w.id,tags,"LineString",positions(route));
    }
    if(progress) progress(1);
}
void SpatialExport::finish(const SpatialProgress &progress) {
    auto &s=*state;s.check();
    if(s.db) s.db->finish(progress);
    else {
        s.write("],\"sources\":"+QJsonDocument(s.sources).toJson(QJsonDocument::Compact)+",\"issueCount\":"+QByteArray::number(s.count.issues)+",\"issueExamples\":"+QJsonDocument(s.issueExamples).toJson(QJsonDocument::Compact)+"}");
        if(!s.json->commit()) fail(s.json->errorString());
    }
}
qint64 SpatialExport::rowWriteNanoseconds() const {return state->rowWriteNs;}
SpatialCounts SpatialExport::counts() const {return state->count;}
QString SpatialCounts::summary() const {
    return QStringLiteral("点 %1，线 %2，面 %3，来源关系 %4，诊断 %5").arg(points).arg(lines).arg(areas).arg(relations).arg(issues);
}
}
