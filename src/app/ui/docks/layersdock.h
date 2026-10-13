// ============================================================================
// layersdock.h —— 图层停靠面板
// 所属：src/app/ui/docks（osm_workbench 可执行目标）
//
// 作用：列出节点 / 路径 / 关系三个图层，每层带勾选框与要素计数，仿
//       merkaartor 左侧的图层树。
// 思路：勾选状态通过 layerVisibilityChanged 转发给中央画布的图层开关；数量
//       由 AppController 的统计刷新。目前画布尚未渲染几何，勾选的效果是「画布
//       记录该开关状态」，几何渲染接入后立即生效，无需再改本面板。
// 调用：MainWindow 装配到左侧停靠区。
// ============================================================================

#pragma once

#include <QDockWidget>

QT_BEGIN_NAMESPACE
class QTreeWidget;
class QTreeWidgetItem;
QT_END_NAMESPACE

class AppController;

namespace app {

class LayersDock : public QDockWidget
{
    Q_OBJECT
public:
    explicit LayersDock(AppController *ctrl, QWidget *parent = nullptr);

signals:
    // layer 取值同 app::MapCanvasWidget::Layer（0=节点 1=路径 2=关系）
    void layerVisibilityChanged(int layer, bool visible);

private slots:
    void refreshCounts();
    void onItemChanged(QTreeWidgetItem *item, int column);

private:
    AppController *m_ctrl = nullptr;
    QTreeWidget *m_tree = nullptr;
    QTreeWidgetItem *m_items[3] = { nullptr, nullptr, nullptr };
    bool m_updating = false; // 防止刷新文本时把勾选变更当成用户操作回灌
};

} // namespace app
