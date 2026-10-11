// ============================================================================
// osmdata.h —— 全项目的中枢数据容器 OsmData
// 所属：src/core/model（osm_core 静态库）
//
// 作用：以 id → 元素 的哈希表持有解析结果（nodes/ways/relations），并携带
//       bounds（文件范围）与 sourceFile 元信息；clear()/isEmpty() 管理状态。
// 思路：QHash 插入/查找均摊 O(1)，满足后续按 id 还原几何/关系的需求；
//       内置 summaryOnly 汇总模式——只累计计数与标签键频次、不保留要素，
//       是 GUI 能以内存量级导入省级大数据的关键（见 add* 的分叉实现）。
// 调用：OsmParser::parse() 逐元素写入；OsmBinary{Reader,Writer} 与
//       OsmJsonExporter 读写；computeStats 统计；App/CLI 以 shared_ptr 持有。
// ============================================================================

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
