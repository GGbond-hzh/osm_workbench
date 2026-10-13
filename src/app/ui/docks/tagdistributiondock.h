// ============================================================================
// tagdistributiondock.h —— 标签分布停靠面板
// 所属：src/app/ui/docks（osm_workbench 可执行目标）
//
// 作用：用两列表格展示出现次数最多的标签键 Top20，次数列以比例条呈现。
// 思路：直接复用 AppController 暴露的 TagCountModel（已按次数降序），额外交
//       付一个 TagBarDelegate 给次数列；无数据时在同一个 Dock 内切换到空态
//       提示，而不是弹窗或留白。
// 调用：MainWindow 装配到右侧停靠区（与概览面板堆叠）。
// ============================================================================

#pragma once

#include <QDockWidget>

QT_BEGIN_NAMESPACE
class QLabel;
class QStackedWidget;
class QTableView;
QT_END_NAMESPACE

class AppController;
class TagCountModel;

namespace app {

class TagDistributionDock : public QDockWidget
{
    Q_OBJECT
public:
    explicit TagDistributionDock(AppController *ctrl, QWidget *parent = nullptr);

private slots:
    // 模型整体重置后刷新列宽与「有数据 / 空态」的切换
    void onModelReset();

private:
    AppController *m_ctrl = nullptr;
    TagCountModel *m_model = nullptr;
    QTableView *m_view = nullptr;
    QStackedWidget *m_stack = nullptr;
    QLabel *m_emptyLabel = nullptr;
};

} // namespace app
