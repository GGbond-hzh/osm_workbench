#pragma once

#include "model/element.h"

#include <QHash>

namespace osm {

struct Bounds {
    bool valid = false;
    double minLat = 0.0;
    double minLon = 0.0;
    double maxLat = 0.0;
    double maxLon = 0.0;
};

class OsmData
{
public:
    void clear();
    bool isEmpty() const;
    void addNode(const Node &node);
    void addWay(const Way &way);
    void addRelation(const Relation &relation);

    QHash<qint64, Node> nodes;
    QHash<qint64, Way> ways;
    QHash<qint64, Relation> relations;
    // GUI 的概览和标签页只需要这些汇总数据。启用后不保留完整要素，
    // 使城市级 OSM/PBF 文件不会因模型常驻而耗尽内存。
    bool summaryOnly = false;
    qint64 summaryNodeCount = 0;
    qint64 summaryWayCount = 0;
    qint64 summaryRelationCount = 0;
    QHash<QString, qint64> summaryTagKeyCounts;
    Bounds bounds;
    QString sourceFile;
};

} // namespace osm
