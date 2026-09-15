#pragma once

#include <QDataStream>
#include <QString>
#include <QVector>

namespace osm {

struct Tag {
    QString key;
    QString value;
};

inline QDataStream &operator<<(QDataStream &s, const Tag &t)
{
    return s << t.key << t.value;
}

inline QDataStream &operator>>(QDataStream &s, Tag &t)
{
    return s >> t.key >> t.value;
}

struct Node {
    qint64 id = 0;
    double lat = 0.0;
    double lon = 0.0;
    QVector<Tag> tags;
};

struct Way {
    qint64 id = 0;
    QVector<qint64> nodeIds;
    QVector<Tag> tags;
};

struct RelationMember {
    enum class Type { Node, Way, Relation };

    Type type = Type::Node;
    qint64 ref = 0;
    QString role;
};

inline QDataStream &operator<<(QDataStream &s, const RelationMember &m)
{
    return s << static_cast<qint32>(m.type) << m.ref << m.role;
}

inline QDataStream &operator>>(QDataStream &s, RelationMember &m)
{
    qint32 type = 0;
    s >> type >> m.ref >> m.role;
    m.type = static_cast<RelationMember::Type>(type);
    return s;
}

struct Relation {
    qint64 id = 0;
    QVector<RelationMember> members;
    QVector<Tag> tags;
};

} // namespace osm
