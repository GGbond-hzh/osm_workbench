// ============================================================================
// attributeclean.h —— 道路属性安全清洗
// 所属：src/core/algo/cleaner（osm_core 静态库）
//
// 作用：在一份已清洗的 OsmData 上处理AttributeReport中可确定的问题：
//       · 仅有多语言 name:* 时提升一个有效值为主 name；
//       · 删除非法 oneway 标签，使道路回落到默认方向规则；
//       · 删除环岛显式 oneway=no；
//       · 高速道路显式 oneway=no 改为单行。
//       完全缺名和单行方向连续性冲突不伪造、不强行反转道路。
// ============================================================================

#pragma once

#include "algo/qa/attributecheck.h"
#include "data/osm/osmdata.h"

#include <atomic>
#include <functional>

namespace osm {
namespace cleaner {

struct AttributeCleanOptions {
    bool promoteMultilingualNames = true;
    bool normalizeInvalidOneway = true;
    bool fixRoundaboutOneway = true;
    bool fixMotorwayOneway = true;
};

struct AttributeCleanStats {
    qint64 promotedMultilingualNames = 0;
    qint64 normalizedOnewayTags = 0;
    qint64 roundaboutOnewayFixed = 0;
    qint64 motorwayOnewayFixed = 0;
    qint64 unresolvedMissingNames = 0;
    qint64 unresolvedOnewayConflicts = 0;
    QString error;

    bool ok() const { return error.isEmpty(); }
};

AttributeCleanStats cleanAttributesInPlace(
    OsmData &data, const qa::AttributeReport &report,
    const AttributeCleanOptions &options = {},
    std::function<void(double)> progress = {},
    std::atomic_bool *cancel = nullptr);

} // namespace cleaner
} // namespace osm
