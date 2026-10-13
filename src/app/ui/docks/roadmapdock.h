// ============================================================================
// roadmapdock.h —— 功能路线图停靠面板
// 所属：src/app/ui/docks（osm_workbench 可执行目标）
//
// 作用：按作业分组列出全部功能条目及其实现状态、依赖模块，双击任意条目
//       弹出规划说明对话框。
// 思路：整棵树由 FeatureCatalog 渲染，与菜单栏、工具栏共用同一份数据——这
//       正是「单一数据源」的验证：目录改一处，菜单与路线图同时变化。
// 调用：MainWindow 装配（默认隐藏，由「帮助 → 功能路线图」唤出）。
// ============================================================================

#pragma once

#include <QDockWidget>

QT_BEGIN_NAMESPACE
class QCheckBox;
class QTreeWidget;
class QTreeWidgetItem;
QT_END_NAMESPACE

namespace app {

class RoadmapDock : public QDockWidget
{
    Q_OBJECT
public:
    explicit RoadmapDock(QWidget *parent = nullptr);

private slots:
    void rebuild();
    void onItemActivated(QTreeWidgetItem *item, int column);

private:
    void loadTree();
    void applyItemStyle(QTreeWidgetItem *item, bool planned);

    QTreeWidget *m_tree = nullptr;
    QCheckBox *m_onlyPlanned = nullptr;
};

} // namespace app
