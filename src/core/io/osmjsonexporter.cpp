#include "io/osmjsonexporter.h"
#include "model/osmdata.h"

#include <QIODevice>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>

namespace osm::io {

namespace {

// 标签列表 → JSON 数组 [{"k": ..., "v": ...}, ...]
QJsonArray tagsToJson(const QVector<Tag> &tags)
{
    QJsonArray array;
    for (const Tag &t : tags)
        array.append(QJsonObject{{QStringLiteral("k"), t.key}, {QStringLiteral("v"), t.value}});
    return array;
}

} // namespace

bool OsmJsonExporter::write(QIODevice &out, const OsmData &data, QString *error)
{
    // JSON 结构：{source_file, nodes[], ways[], relations[]}
    // 字段命名与 OSM 惯例一致：nds（路径节点）、members（关系成员）

    // nodes：id/lat/lon/tags
    QJsonArray nodes;
    for (auto it = data.nodes.cbegin(); it != data.nodes.cend(); ++it) {
        const Node &n = it.value();
        nodes.append(QJsonObject{{QStringLiteral("id"), n.id},
                                 {QStringLiteral("lat"), n.lat},
                                 {QStringLiteral("lon"), n.lon},
                                 {QStringLiteral("tags"), tagsToJson(n.tags)}});
    }

    // ways：id/nds（节点引用序列）/tags
    QJsonArray ways;
    for (auto it = data.ways.cbegin(); it != data.ways.cend(); ++it) {
        const Way &w = it.value();
        QJsonArray refs;
        for (const qint64 ref : w.nodeIds)
            refs.append(ref);
        ways.append(QJsonObject{{QStringLiteral("id"), w.id},
                                {QStringLiteral("nds"), refs},
                                {QStringLiteral("tags"), tagsToJson(w.tags)}});
    }

    // relations：id/members（type/ref/role）/tags
    QJsonArray relations;
    for (auto it = data.relations.cbegin(); it != data.relations.cend(); ++it) {
        const Relation &r = it.value();
        QJsonArray members;
        for (const RelationMember &m : r.members) {
            // 枚举转字符串，保持 JSON 可读性
            QString type;
            switch (m.type) {
            case RelationMember::Type::Node: type = QStringLiteral("node"); break;
            case RelationMember::Type::Way: type = QStringLiteral("way"); break;
            case RelationMember::Type::Relation: type = QStringLiteral("relation"); break;
            }
            members.append(QJsonObject{{QStringLiteral("type"), type},
                                       {QStringLiteral("ref"), m.ref},
                                       {QStringLiteral("role"), m.role}});
        }
        relations.append(QJsonObject{{QStringLiteral("id"), r.id},
                                     {QStringLiteral("members"), members},
                                     {QStringLiteral("tags"), tagsToJson(r.tags)}});
    }

    // 组装根对象并整块写出（缩进格式便于阅读）
    QJsonObject root;
    root.insert(QStringLiteral("source_file"), data.sourceFile);
    root.insert(QStringLiteral("nodes"), nodes);
    root.insert(QStringLiteral("ways"), ways);
    root.insert(QStringLiteral("relations"), relations);

    const QByteArray bytes = QJsonDocument(root).toJson(QJsonDocument::Indented);
    if (out.write(bytes) != bytes.size()) {
        if (error)
            *error = QStringLiteral("JSON 写入失败");
        return false;
    }
    return true;
}

} // namespace osm::io
