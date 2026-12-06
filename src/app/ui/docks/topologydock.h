// ============================================================================
// topologydock.h —— 拓扑检查结果面板
// 所属：src/app/ui/docks（osm_workbench 可执行目标）
//
// 作用：展示 AppController 缓存的 TopologyReport：顶部一行摘要，下面三个标签页
//       分别列出悬挂边 / 孤立节点 / 重复节点明细，底部一个「导出清单…」按钮。
// 思路：面板不自己跑检查、也不自己解析——它只把控制器里的报告搬上屏幕，于是
//       「解析一次、三项全算并缓存」的策略在界面上自然成立：三个菜单命令只是
//       切标签页，同一个报告用三次。空态与内容同样用 QStackedWidget 切换，与
//       标签分布面板保持一致的观感。
//       明细表格用 TopologyIssueModel 直接读报告，不复制数据（省级数据下三类
//       明细合计可达数万行）。报告的生命周期由控制器掌握，因此每次报告变化时
//       MainWindow 必须调用 refresh() 或 clear()，本面板不做任何缓存。
// 调用：MainWindow 装配到右侧停靠区；双击表格行 → issueActivated() 交给画布定位；
//       「导出清单…」→ exportRequested() 交给 MainWindow（与既有导出流程一致，
//       文件对话框与事件日志都留在外壳层）。
// ============================================================================

#pragma once

#include "algo/qa/topologycheck.h"

#include <QDockWidget>

QT_BEGIN_NAMESPACE
class QLabel;
class QComboBox;
class QSortFilterProxyModel;
class QStackedWidget;
class QTableView;
class QTabWidget;
class QPushButton;
class QToolButton;
QT_END_NAMESPACE

class AppController;

namespace app {

class TopologyIssueModel;

class TopologyDock : public QDockWidget
{
    Q_OBJECT
public:
    explicit TopologyDock(AppController *ctrl, QWidget *parent = nullptr);

    // 按控制器当前缓存的报告刷新：无报告则退回空态
    void refresh();
    // 丢弃结果、回到空态（换文件、清空、重新解析时调用）
    void clear();
    void markStale();

    // 切到某一类问题的标签页（三条菜单命令的落点）
    void showIssueType(osm::qa::IssueType type);

signals:
    void editFeatureRequested(int type, qint64 id);
    void recheckRequested();
    // 双击明细行：请求把画布定位到该问题点
    void issueActivated(double lon, double lat, const QString &label);
    void issuePreviewRequested(double lon, double lat, const QString &label);
    void issuePreviewCleared();
    // 点击「导出清单…」：文件对话框与写盘由 MainWindow 处理
    void exportRequested();

private:
    // 装配一个标签页（视图 + 模型），返回视图；模型经 modelOut 带出
    QTableView *createPage(osm::qa::IssueType type, TopologyIssueModel **modelOut);
    // 双击行的公共处理：取回原条目并发出定位请求
    void activateRow(TopologyIssueModel *model, const QModelIndex &index, bool zoom = true);
    void updateFilterCount();
    // 刷新标签标题上的计数（「悬挂边（2）」这类）
    void updateTabTitles();
    void updateSelectionActions();
    QPushButton *m_edit = nullptr;
    QPushButton *m_export = nullptr;
    QToolButton *m_locate = nullptr;
    QToolButton *m_recheck = nullptr;

    AppController *m_ctrl = nullptr;

    QStackedWidget *m_stack = nullptr;
    QLabel *m_emptyLabel = nullptr;
    QWidget *m_content = nullptr;
    QLabel *m_summaryLabel = nullptr;
    QLabel *m_filterCount = nullptr;
    QComboBox *m_verdict = nullptr;
    QSortFilterProxyModel *m_danglingFilter = nullptr;
    QTabWidget *m_tabs = nullptr;

    TopologyIssueModel *m_danglingModel = nullptr;
    TopologyIssueModel *m_isolatedModel = nullptr;
    TopologyIssueModel *m_duplicateModel = nullptr;
    QTableView *m_danglingView = nullptr;
    QTableView *m_isolatedView = nullptr;
    QTableView *m_duplicateView = nullptr;
};

} // namespace app
