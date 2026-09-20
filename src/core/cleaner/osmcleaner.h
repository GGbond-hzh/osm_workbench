#pragma once

#include <QFlags>
#include <QString>

namespace osm {

class OsmData;

namespace cleaner {

// 清洗规则——以位标志表达，既可单独启用（便于测试与按需调用），也可组合成整套规则
enum class Rule {
    InvalidCoordinates = 1 << 0, // 坐标越界：lat/lon 超出合法范围
    DanglingReferences = 1 << 1, // 悬空引用：way/member 指向不存在的元素
    TagCleanup         = 1 << 2, // 标签清理：去空白、剔除空 key、同 key 去重
    OrphanNodes        = 1 << 3, // 孤立节点：无引用且无标签
    DuplicateWayNodes  = 1 << 4, // Way 连续重复节点（坐标相同的相邻点）
    ZeroLengthWays     = 1 << 5, // 零长度 Way：全部节点同一坐标
    DuplicateElements  = 1 << 6, // 完全重复要素去重（同类型、同几何、同标签）
    Multipolygon       = 1 << 7, // Multipolygon 关系校验（成员合法性、环闭合）
    DirtyTagValues     = 1 << 8, // 标签脏值：控制字符、超长字符串
};
Q_DECLARE_FLAGS(Rules, Rule)
Q_DECLARE_OPERATORS_FOR_FLAGS(Rules)

// 标签 value 长度上限（字符数），超过即视为脏值
inline constexpr int kMaxTagValueLength = 1024;

// 全部规则
inline constexpr Rules kAllRules =
    Rule::InvalidCoordinates | Rule::DanglingReferences | Rule::TagCleanup | Rule::OrphanNodes
    | Rule::DuplicateWayNodes | Rule::ZeroLengthWays | Rule::DuplicateElements | Rule::Multipolygon
    | Rule::DirtyTagValues;

// 清洗结果统计——各字段为本次实际剔除的数量
struct CleanReport {
    qint64 nodesRemoved = 0;
    qint64 waysRemoved = 0;
    qint64 relationsRemoved = 0;
    qint64 nodeRefsRemoved = 0; // way 中剔除的 nd 引用数
    qint64 membersRemoved = 0;  // relation 中剔除的 member 数
    qint64 tagsRemoved = 0;     // 剔除的标签数
};

// 就地清洗 data，按固定依赖顺序执行 rules 中启用的规则，返回剔除统计。
// 规则间存在依赖（如去重需在标签清理之后），顺序由本函数内部约定，调用方无需关心。
CleanReport clean(OsmData &data, Rules rules = kAllRules);

} // namespace cleaner
} // namespace osm
