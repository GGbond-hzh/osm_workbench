// ============================================================================
// editmodel.h —— 编辑请求、可逆补丁与剪贴板的数据契约
// 所属：src/app（osm_workbench 可执行目标）
//
// 作用：定义「一次编辑要做什么」（EditRequest）、「这次编辑动了哪些要素」
//      （EditPatch）与「复制出来的要素快照」（EditClipboard）三份纯数据，
//      以及三个纯函数实现：applyEdit / applyPatch / pasteRequest。
// 思路：编辑一律「读快照 → 产新快照」，调用方拿到的永远是新的
//      shared_ptr<const OsmData>，失败时原有数据分毫不动。撤销不做整份
//      数据快照（省级文件一份就是几百 MB），而是让 applyEdit 顺手记下被
//      改动要素的前后状态，撤销就是把「前」写回、重做就是把「后」写回。
// 调用：AppController 在后台线程调用；测试直接构造 OsmData 断言结果。
// ============================================================================

#pragma once
#include "data/osm/osmdata.h"
#include <QPointF>
#include <QString>
#include <QVector>
#include <memory>

namespace app {
// id == 0 creates a new feature; existing IDs are never reassigned.
struct EditRequest {
    int type = 0; // node=0, way=1, existing relation=2
    qint64 id = 0;
    double lon = 0, lat = 0;
    QVector<osm::Tag> tags;
    QVector<qint64> nodeIds;
    QVector<osm::RelationMember> members;
    QVector<QPointF> coordinates; // alternative to node IDs, for new ways only
    bool area = false;
    // 删除 type/id 指定的要素：节点会从引用路径中摘掉，路径会连带清掉只属于
    // 它的无标签节点，关系只删自己。仍被上层引用的删除请求一律拒绝。
    bool remove = false;
};

// 某个要素在一次编辑里的前后状态。has* 为 false 表示该侧不存在——撤销一条
// 「新增节点」就是把 after 删掉，撤销一条「删除路径」就是把 before 写回。
template <class T>
struct EditChange {
    qint64 id = 0;
    bool hadBefore = false;
    bool hasAfter = false;
    T before;
    T after;
};

struct EditPatch {
    QVector<EditChange<osm::Node>> nodes;
    QVector<EditChange<osm::Way>> ways;
    QVector<EditChange<osm::Relation>> relations;
    QString label; // 动作描述，撤销/重做提示直接用它
    bool empty() const { return nodes.isEmpty() && ways.isEmpty() && relations.isEmpty(); }
};

struct EditResult {
    std::shared_ptr<osm::OsmData> data;
    qint64 id = 0;
    QString error;
    QString label;
    // applyEdit 产出的可逆记录；applyPatch 不回填（回放不会产生新历史）
    std::shared_ptr<EditPatch> patch;
};

EditResult applyEdit(const osm::OsmData &source, const EditRequest &request);

// forward=true 写入「改动后」，false 恢复「改动前」。source 必须是该补丁被
// 记录时的那一版数据，否则结果不可预期（调用方用编辑历史保证这一点）。
EditResult applyPatch(const osm::OsmData &source, const EditPatch &patch, bool forward);

// 复制出来的要素：只保留标签与经纬度坐标。粘贴一律新建节点（路径用坐标建线），
// 因此不会把别的路径也在用的节点从原图里「偷」出来。
struct EditClipboard {
    bool valid = false;
    int type = 0;
    bool area = false;
    qint64 sourceId = 0;
    QVector<osm::Tag> tags;
    QVector<QPointF> coordinates; // (经度, 纬度)
};

// 由剪贴板生成「新建」请求。hasAnchor 为真时把几何中心平移到锚点（右键菜单
// 在鼠标处粘贴）；为假时按 pasteIndex 错开固定步长，连续 Ctrl+V 不会叠在一起。
EditRequest pasteRequest(const EditClipboard &clipboard, bool hasAnchor,
                         double anchorLon, double anchorLat, int pasteIndex);

// 路径是否按面处理：只看显式 area=yes，不看「首尾同点」——闭合的环岛或步行
// 环线是闭合道路，不是面，复制粘贴时不能给它加上 area=yes。
bool areaWay(const osm::Way &way);
}
