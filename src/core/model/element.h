#pragma once

// 核心数据模型的基本元素类型定义。
// OSM 规范中 node/way/relation 及其标签的 C++ 表示，供解析器、IO、统计等模块共享。
// 同时提供 QDataStream 流操作符，供 .osmx 中间格式序列化复用（见 io/ 模块）。

#include <QDataStream>
#include <QString>
#include <QVector>

namespace osm {

// OSM 标签：键值对。node/way/relation 都可携带 0..N 个标签。
struct Tag {
    QString key;
    QString value;
};

// 流操作符：把 Tag 序列化为 "key, value" 两个字符串。
// 定义在模型层而非 io 层，是为了让 QVector<Tag> 能被 QDataStream 直接整体流式读写。
inline QDataStream &operator<<(QDataStream &s, const Tag &t)
{
    return s << t.key << t.value;
}

inline QDataStream &operator>>(QDataStream &s, Tag &t)
{
    return s >> t.key >> t.value;
}

// OSM 节点：一个地理点。id 为 OSM 全局 64 位标识，lat/lon 为 WGS84 坐标（度）。
struct Node {
    qint64 id = 0;
    double lat = 0.0;
    double lon = 0.0;
    QVector<Tag> tags;
};

// OSM 路径：由有序节点序列构成（如道路、建筑物轮廓），nodeIds 引用节点 id。
struct Way {
    qint64 id = 0;
    QVector<qint64> nodeIds;
    QVector<Tag> tags;
};

// 关系成员：关系中的一个引用条目。
struct RelationMember {
    enum class Type { Node, Way, Relation };

    // 注意：成员声明顺序即聚合初始化顺序，即 {Type, ref, role}
    Type type = Type::Node; // 被引用元素的类型
    qint64 ref = 0;         // 被引用元素的 id
    QString role;           // 成员角色（如 "outer"、"admin_centre"）
};

// 流操作符：类型枚举按 qint32 序列化，保证格式稳定、可校验。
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

// OSM 关系：元素之间的关系（如 multipolygon 多边形、公交线路）。
struct Relation {
    qint64 id = 0;
    QVector<RelationMember> members;
    QVector<Tag> tags;
};

} // namespace osm
