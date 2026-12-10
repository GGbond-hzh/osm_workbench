// ============================================================================
// featuresearch.h —— 画布查找栏的检索核心
//
// 作用：在一份 MapScene 上按名称 / ID / 标签键值找出要素，供「查找要素」
//       定位与选中。纯数据 + 纯函数，不依赖 QtWidgets，界面与测试共用一份。
// 思路：检索直接跑在 MapScene 上而不是 OsmData：
//       - features 已含全部 way + multipolygon 关系，带 tags 与 bounds；
//       - pointIds/points 含全部有效节点，pointTags 只收录有标签的节点，
//         正好是要按名称命中的那一批，扫它等于免费跳过几百万未标注节点；
//       - 命中的 index 就是 MapSelection 要的下标，选中与高亮零转换；
//       - bounds 现成，缩放不必再遍历几何。
//       代价是非 multipolygon 关系（route / boundary 等）不进场景，搜不到 ——
//       搜到了也选不中、画不出，只会让「已定位」变成一句空话，故刻意舍弃。
// 调用：MainWindow::onSearchRequested()；测试见 tests/tst_featuresearch.cpp。
// ============================================================================

#pragma once

#include "data/osm/element.h"
#include "mapscene.h"

#include <QRectF>
#include <QString>
#include <QVector>
#include <memory>

namespace app {

/** 查询串的三种解释。见 searchModeFor()。 */
enum class SearchMode {
    Name,          // 名称包含（不区分大小写）
    Id,            // 纯数字 = 要素 ID 精确匹配
    TagExpression, // key=value 键值匹配；value 为空表示「只要有这个键」
};

/** 一条命中。index 是 MapScene 内的下标（layer==0 指 points，否则指 features）。 */
struct FeatureHit {
    QString fileId;
    std::shared_ptr<const MapScene> scene;
    int layer = -1;
    int index = -1;
    qint64 id = 0;
    QVector<osm::Tag> tags;
    QRectF bounds; // 经纬度矩形；节点退化为一个点
    QString displayName;

    bool valid() const { return scene && index >= 0; }
    /** 直接喂给 MapCanvasWidget::selectFeature()，不必再算下标。 */
    MapSelection selection() const;
};

/**
 * 查询串怎么解释：
 * - 去掉一个可选的 '#' 后全是数字 → Id（`#123`、`123` 都行）；
 * - 含 '=' 且左侧非空 → TagExpression（`amenity=school`、`name=`）；
 * - 其余 → Name。
 * 明确规则集中在函数里，界面层不自己判断。
 */
SearchMode searchModeFor(const QString &query);

/** 显示名优先级：name → name:zh → name:en → ref → 「路径 #123」。 */
QString featureDisplayName(const QVector<osm::Tag> &tags, int layer, qint64 id);

/**
 * 在 scene 里检索。结果按「节点 → 路径 → 关系」稳定排序，翻页不会跳来跳去。
 * limit 是上限（默认 500）：病态查询（如只输一个 "a"）不该把内存打满，
 * 调用方据返回数量与 limit 的关系决定要不要提示「仅显示前 N 条」。
 */
QVector<FeatureHit> searchFeatures(const QString &fileId,
                                   const std::shared_ptr<const MapScene> &scene,
                                   const QString &query,
                                   int limit = 500);

} // namespace app
