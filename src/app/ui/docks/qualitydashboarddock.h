// ============================================================================
// qualitydashboarddock.h —— 数据质量可视化仪表盘
// 所属：src/app/ui/docks（osm_workbench 可执行目标）
//
// 作用：集中展示总分环、四维雷达、问题分布、修复前后对比与关键计数。
// 思路：面板只读 AppController 的当前评分和图层基线，不复制检测逻辑。首次
//       完整检查由控制器保存基线；编辑后旧报告失效，重新检查即可看到对比。
// 调用：MainWindow 作为右侧停靠页装配；菜单「数据质量可视化仪表盘」唤出。
// ============================================================================

#pragma once

#include "issuecounts.h"

#include <QDockWidget>

QT_BEGIN_NAMESPACE
class QLabel;
class QPushButton;
class QStackedWidget;
class QTableWidget;
class QBoxLayout;
QT_END_NAMESPACE

class AppController;

namespace app {

class BeforeAfterChart;
class IssueDistributionChart;
class QualityRadarChart;
class QualityScoreRing;

class QualityDashboardDock : public QDockWidget
{
    Q_OBJECT

public:
    explicit QualityDashboardDock(AppController *ctrl, QWidget *parent = nullptr);
    void refresh();

protected:
    void resizeEvent(QResizeEvent *event) override;

signals:
    void runChecksRequested();
    void cleanRequested();
    void focusFirstIssueRequested();

private:
    void configureScoring();
    void importRoadReference();
    void updateComparisonTable(const IssueSnapshot &before, bool hasBefore,
                               const IssueSnapshot &current, bool hasCurrent);
    void updateHeader(const IssueSnapshot &current,
                      const IssueSnapshot &before, bool hasBefore);

    AppController *m_ctrl = nullptr;
    QStackedWidget *m_stack = nullptr;
    QLabel *m_empty = nullptr;
    QWidget *m_content = nullptr;
    QLabel *m_header = nullptr;
    QLabel *m_explanation = nullptr;
    QLabel *m_lastRepair = nullptr;
    QualityScoreRing *m_ring = nullptr;
    QualityRadarChart *m_radar = nullptr;
    IssueDistributionChart *m_issues = nullptr;
    BeforeAfterChart *m_comparison = nullptr;
    QTableWidget *m_table = nullptr;
    QTableWidget *m_scoreTable = nullptr;
    QPushButton *m_run = nullptr;
    QPushButton *m_importReference = nullptr;
    QLabel *m_referenceStatus = nullptr;
    QPushButton *m_repair = nullptr;
    QPushButton *m_focus = nullptr;
    QPushButton *m_export = nullptr;
    QPushButton *m_settings = nullptr;
    QLabel *m_coverage = nullptr;
    QLabel *m_nextStep = nullptr;
    QBoxLayout *m_chartsRow = nullptr;
};

} // namespace app
