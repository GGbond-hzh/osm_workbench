// ============================================================================
// overviewdock.h —— 概览统计停靠面板
// 所属：src/app/ui/docks（osm_workbench 可执行目标）
//
// 作用：展示「数据源信息 + 四个统计卡片（节点/路径/关系/耗时）+ 解析结果
//       文本」，即旧 QML OverviewPage 的内容，改为停靠面板形态。
// 思路：卡片数值与解析结果都从 AppController 的结构化 getter 取，不再解析
//       本地化的 statsText（后者仅作为「解析结果」原样展示，保持与 CLI 输出
//       一致）。未加载数据时四张卡片显示占位符。
// 调用：MainWindow 装配到右侧停靠区并置顶。
// ============================================================================

#pragma once

#include <QDockWidget>

QT_BEGIN_NAMESPACE
class QLabel;
QT_END_NAMESPACE

class AppController;

namespace app {

class StatCardWidget;

class OverviewDock : public QDockWidget
{
    Q_OBJECT
public:
    explicit OverviewDock(AppController *ctrl, QWidget *parent = nullptr);

public slots:
    void refresh();

private:
    AppController *m_ctrl = nullptr;
    QLabel *m_fileName = nullptr;
    QLabel *m_fileFormat = nullptr;
    QLabel *m_fileSize = nullptr;
    StatCardWidget *m_nodes = nullptr;
    StatCardWidget *m_ways = nullptr;
    StatCardWidget *m_relations = nullptr;
    StatCardWidget *m_elapsed = nullptr;
    QLabel *m_resultText = nullptr;
};

} // namespace app
