// ============================================================================
// osmdata.h —— 全项目的中枢数据容器 OsmData
// 所属：src/core/model（osm_core 静态库）
//
// 作用：以 id → 元素 的哈希表持有解析结果（nodes/ways/relations），并携带
//       bounds（文件范围）与 sourceFile 元信息；clear()/isEmpty() 管理状态。
// 思路：QHash 插入/查找均摊 O(1)，满足后续按 id 还原几何/关系的需求；
//       内置 summaryOnly 汇总模式——只累计计数与标签键频次、不保留要素，
//       是 GUI 能以内存量级导入省级大数据的关键（见 add* 的分叉实现）。
//       文件范围有两条来源：文件声明的 bounds，与 addNode() 顺带累计的
//       nodeExtent，二者由 finalizeBounds() 在解析末尾合并。
// 调用：OsmParser::parse() 逐元素写入；OsmBinary{Reader,Writer} 与
//       OsmJsonExporter 读写；computeStats 统计；App/CLI 以 shared_ptr 持有。
// ============================================================================

#pragma once

#include "data/osm/element.h"

#include <QHash>
#include <functional>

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
    void addNode(Node &&node);
    void addWay(const Way &way);
    void addWay(Way &&way);
    void addRelation(const Relation &relation);
    void addRelation(Relation &&relation);

    // 解析结束（成功）时由解析器调用一次：若文件自身没有声明范围，就用解析
    // 过程中累计的节点范围补上。必须在解析末尾调用，不能提前，也不能省略——
    // 见 nodeExtent 的说明。
    void finalizeBounds();

    QHash<qint64, Node> nodes;
    QHash<qint64, Way> ways;
    QHash<qint64, Relation> relations;
    // GUI 的概览和标签页只需要这些汇总数据。启用后不保留完整要素，
    // 使城市级 OSM/PBF 文件不会因模型常驻而耗尽内存。
    bool summaryOnly = false;
    // Optional streaming selection for reference lookups; never used by normal imports.
    // Kept across clear(), like summaryOnly, so parsers may reset their destination.
    std::function<bool(RelationMember::Type, qint64)> retainElement;
    qint64 summaryNodeCount = 0;
    qint64 summaryWayCount = 0;
    qint64 summaryRelationCount = 0;
    QHash<QString, qint64> summaryTagKeyCounts;
    // 文件范围。含义是「这个文件覆盖的地理范围」：OSM XML 的 <bounds>、.osmx
    // 头部都会带上它，读出来就是权威值；PBF 与不带 <bounds> 的 XML 没有声明，
    // 只能靠下面 nodeExtent 在解析过程中现算。
    Bounds bounds;
    // 解析过程中累计的节点经纬度极值——只进不出，由 addNode() 更新。
    // 为什么不直接遍历 nodes 算：summaryOnly 模式下节点根本不入库
    // （addNode 只累加计数），而 GUI 导入省级 PBF 走的正是这条路；
    // 遍历实测的另一个代价是要么等解析完再扫一遍全部节点，要么让解析器把
    // 中间状态搬来搬去。放在 addNode() 里累加则是零额外开销（每节点 4 次比较）。
    Bounds nodeExtent;
    QString sourceFile;
private:
    void extendBounds(const Node &node);
};

} // namespace osm
