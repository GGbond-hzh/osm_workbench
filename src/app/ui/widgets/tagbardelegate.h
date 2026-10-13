// ============================================================================
// tagbardelegate.h —— 标签分布的条形委托
// 所属：src/app/ui/widgets（osm_workbench 可执行目标）
//
// 作用：为「出现次数」列画一条按最大值归一的横向比例条，并在右侧叠加千分位
//       数字，让 Top20 的分布一眼可比较。
// 思路：条形长度 = 本行次数 / 模型最大值（TagCountModel 已按次数降序，故最大
//       值即第 0 行）。颜色按行号取模在强调色/蓝/绿之间轮换，相邻行易于区分。
//       委托属于自绘范畴，需在主题变化时让视图重绘（由 Dock 负责 repaint）。
// 调用：TagDistributionDock 只把它装在 CountColumn 上，键名列仍走默认绘制。
// ============================================================================

#pragma once

#include <QStyledItemDelegate>

class TagCountModel;

namespace app {

class TagBarDelegate : public QStyledItemDelegate
{
    Q_OBJECT
public:
    // model 用于读取最大值做归一；为空时所有条形按满宽绘制
    explicit TagBarDelegate(TagCountModel *model, QObject *parent = nullptr);

    void paint(QPainter *painter, const QStyleOptionViewItem &option,
               const QModelIndex &index) const override;
    QSize sizeHint(const QStyleOptionViewItem &option, const QModelIndex &index) const override;

private:
    TagCountModel *m_model = nullptr;
};

} // namespace app
