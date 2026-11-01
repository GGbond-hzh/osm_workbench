// ============================================================================
// element.h —— OSM 三要素（Node/Way/Relation）与标签 Tag 的数据结构定义
// 所属：src/core/model（osm_core 静态库）
//
// 作用：定义解析产出的最小数据单元：Tag（键值对）、Node（点）、Way（路径）、
//       RelationMember / Relation（关系）。
// 思路：全部为纯值语义结构体（无指针、无继承、可拷贝），不写业务逻辑；
//       Way 只保存节点 id 引用而非坐标副本，避免几何数据重复存储；
//       Tag/成员提供 QDataStream 的 << >> 运算符，供 .osmx 读写直接复用。
// 调用：osmdata.h 将其组装为 OsmData 容器；parser/ 负责填充；io/ 负责序列化；
//       stats/ 读取标签做统计。
// ============================================================================

#pragma once

#include <QDataStream>
#include <QString>
#include <QVector>
#include <limits>

namespace osm {

// UTC milliseconds since epoch; unknown metadata must never look like fresh data.
inline constexpr qint64 kUnknownTimestamp = std::numeric_limits<qint64>::min();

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
    qint64 timestampMs = kUnknownTimestamp;
};

struct Way {
    qint64 id = 0;
    QVector<qint64> nodeIds;
    QVector<Tag> tags;
    qint64 timestampMs = kUnknownTimestamp;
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
    qint64 timestampMs = kUnknownTimestamp;
};

} // namespace osm
