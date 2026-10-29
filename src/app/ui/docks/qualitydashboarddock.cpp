// ============================================================================
// qualitydashboarddock.cpp —— 数据质量仪表盘装配与数据刷新
// 所属：src/app/ui/docks（osm_workbench 可执行目标）
// ============================================================================

#include "qualitydashboarddock.h"

#include "appcontroller.h"
#include "ui/widgets/qualitycharts.h"

#include <QAbstractItemView>
#include <QFrame>
#include <QHeaderView>
#include <QHBoxLayout>
#include <QLabel>
#include <QLocale>
#include <QPushButton>
#include <QScrollArea>
#include <QStackedWidget>
#include <QTableWidget>
#include <QTableWidgetItem>
#include <QVBoxLayout>

#include <algorithm>

namespace app {

namespace {

QString countText(qint64 value)
{
    return QLocale().toString(value);
}

QTableWidgetItem *centeredItem(const QString &text)
{
    auto *item = new QTableWidgetItem(text);
    item->setTextAlignment(Qt::AlignCenter);
    return item;
}

QString deltaText(qint64 before, qint64 after)
{
    const qint64 delta = after - before;
    return QStringLiteral("%1%2").arg(delta > 0 ? QStringLiteral("+") : QString()).arg(delta);
}

} // namespace

QualityDashboardDock::QualityDashboardDock(AppController *ctrl, QWidget *parent)
    : QDockWidget(tr("数据质量仪表盘"), parent)
    , m_ctrl(ctrl)
{
    setObjectName(QStringLiteral("QualityDashboardDock"));
    setAllowedAreas(Qt::AllDockWidgetAreas);
    setMinimumWidth(420);

    m_empty = new QLabel(tr("尚无检查数据\n打开并检查一个文件后，仪表盘会显示问题分布和修复前后问题数量。"), this);
    m_empty->setAlignment(Qt::AlignCenter);
    m_empty->setWordWrap(true);
    m_empty->setEnabled(false);

    m_content = new QWidget(this);
    auto *contentLayout = new QVBoxLayout(m_content);
    contentLayout->setContentsMargins(7, 7, 7, 7);
    contentLayout->setSpacing(7);

    m_header = new QLabel(m_content);
    m_header->setWordWrap(true);
    m_header->setTextInteractionFlags(Qt::TextSelectableByMouse);
    contentLayout->addWidget(m_header);

    auto *chartsRow = new QHBoxLayout;
    chartsRow->setSpacing(7);
    m_ring = new QualityScoreRing(m_content);
    m_radar = new QualityRadarChart(m_content);
    chartsRow->addWidget(m_ring, 1);
    chartsRow->addWidget(m_radar, 1);
    contentLayout->addLayout(chartsRow);

    m_issues = new IssueDistributionChart(m_content);
    contentLayout->addWidget(m_issues);

    m_comparison = new BeforeAfterChart(m_content);
    contentLayout->addWidget(m_comparison);

    m_table = new QTableWidget(7, 4, m_content);
    m_table->setObjectName(QStringLiteral("QualityComparisonTable"));
    m_table->setHorizontalHeaderLabels({tr("问题指标"), tr("修复前"), tr("当前"), tr("变化")});
    m_table->verticalHeader()->hide();
    m_table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_table->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_table->setSelectionMode(QAbstractItemView::SingleSelection);
    m_table->setShowGrid(false);
    m_table->setFrameShape(QFrame::NoFrame);
    m_table->verticalHeader()->setDefaultSectionSize(23);
    m_table->horizontalHeader()->setStretchLastSection(false);
    m_table->horizontalHeader()->setSectionResizeMode(0, QHeaderView::Stretch);
    m_table->horizontalHeader()->setSectionResizeMode(1, QHeaderView::Fixed);
    m_table->horizontalHeader()->setSectionResizeMode(2, QHeaderView::Fixed);
    m_table->horizontalHeader()->setSectionResizeMode(3, QHeaderView::Fixed);
    m_table->setColumnWidth(1, 64);
    m_table->setColumnWidth(2, 64);
    m_table->setColumnWidth(3, 64);
    m_table->setMinimumHeight(200);
    contentLayout->addWidget(m_table);

    m_explanation = new QLabel(m_content);
    m_explanation->setWordWrap(true);
    m_explanation->setTextInteractionFlags(Qt::TextSelectableByMouse);
    m_explanation->setObjectName(QStringLiteral("QualityScoreExplanation"));
    contentLayout->addWidget(m_explanation);

    m_lastRepair = new QLabel(m_content);
    m_lastRepair->setObjectName(QStringLiteral("QualityRepairSummary"));
    m_lastRepair->setWordWrap(true);
    m_lastRepair->setTextInteractionFlags(Qt::TextSelectableByMouse);
    m_lastRepair->setVisible(false);
    contentLayout->addWidget(m_lastRepair);

    auto *buttons = new QHBoxLayout;
    m_run = new QPushButton(tr("运行六项检查"), m_content);
    m_run->setObjectName(QStringLiteral("RunQualityChecks"));
    connect(m_run, &QPushButton::clicked, this, &QualityDashboardDock::runChecksRequested);
    m_repair = new QPushButton(tr("一键自动清洗"), m_content);
    m_repair->setObjectName(QStringLiteral("RepairQualityIssues"));
    m_repair->setToolTip(tr("调用现有的一键自动清洗：删除孤立节点、合并重复节点并吸附确认断链；完成后自动复检并刷新问题数量。"));
    connect(m_repair, &QPushButton::clicked, this, &QualityDashboardDock::cleanRequested);
    m_focus = new QPushButton(tr("定位首个问题"), m_content);
    m_focus->setObjectName(QStringLiteral("FocusFirstQualityIssue"));
    connect(m_focus, &QPushButton::clicked, this, &QualityDashboardDock::focusFirstIssueRequested);
    buttons->addWidget(m_run);
    buttons->addWidget(m_repair);
    buttons->addWidget(m_focus);
    buttons->addStretch(1);
    contentLayout->addLayout(buttons);
    contentLayout->addStretch(1);

    auto *scroll = new QScrollArea(this);
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    scroll->setWidget(m_content);

    m_stack = new QStackedWidget(this);
    m_stack->addWidget(m_empty);
    m_stack->addWidget(scroll);
    setWidget(m_stack);

    connect(m_ctrl, &AppController::statsChanged, this, &QualityDashboardDock::refresh);
    connect(m_ctrl, &AppController::activeLayerChanged, this, &QualityDashboardDock::refresh);
    connect(m_ctrl, &AppController::busyChanged, this, &QualityDashboardDock::refresh);
    connect(m_ctrl, &AppController::topologyFinished, this, &QualityDashboardDock::refresh);
    connect(m_ctrl, &AppController::attributesFinished, this, &QualityDashboardDock::refresh);
    connect(m_ctrl, &AppController::allChecksFinished, this, &QualityDashboardDock::refresh);
    connect(m_ctrl, &AppController::autoCleanFinished, this, &QualityDashboardDock::refresh);
    connect(m_ctrl, &AppController::autoCleanFailed, this, [this] { refresh(); });
    connect(m_ctrl, &AppController::editApplied, this, &QualityDashboardDock::refresh);

    refresh();
}

void QualityDashboardDock::refresh()
{
    const IssueSnapshot current = m_ctrl->issueSnapshot();
    const IssueSnapshot before = m_ctrl->issueBaseline();
    const bool hasBefore = before.complete();
    const bool hasCurrent = current.complete();

    if (!m_ctrl->hasStats() && !hasBefore) {
        m_stack->setCurrentWidget(m_empty);
        return;
    }

    m_stack->setCurrentIndex(1);
    updateHeader(current, before, hasBefore);

    const QString pending = m_ctrl->busy() ? tr("检查进行中…") : tr("等待重新检查");
    m_ring->setPlaceholder(m_ctrl->busy() ? pending : tr("当前仅展示检测与修复信息。"));
    m_radar->setPlaceholder(hasCurrent ? tr("质量评价模块待接入") : pending);
    m_issues->setIssues(current);
    m_comparison->setCounts(before, current, hasBefore, hasCurrent);
    updateComparisonTable(before, hasBefore, current, hasCurrent);

    m_run->setText(hasCurrent ? tr("重新检查并刷新") : tr("运行六项检查"));
    m_run->setEnabled(!m_ctrl->busy() && m_ctrl->hasStats());
    m_repair->setEnabled(!m_ctrl->busy() && hasCurrent && current.totalIssues() > 0);
    m_focus->setEnabled(!m_ctrl->busy() && hasCurrent && current.totalIssues() > 0);

    QString explanation;
    if (!hasCurrent) {
        explanation = tr("修复后的旧检测结果已失效，正在或等待重新检查。重新检查完成后，问题数量对比会自动刷新。");
    } else if (!current.complete()) {
        explanation = tr("当前只完成部分检查。完整问题对比需要拓扑检查和道路属性检查都完成。");
    } else {
        explanation = tr("本页只展示检测到的问题数量和修复前后变化，不进行质量评分或优劣评价。质量评价区域保留为空，供后续模块接入。");
    }
    m_explanation->setText(explanation);

    const QString lastRepair = m_ctrl->cleanSummaryText();
    m_lastRepair->setText(lastRepair.isEmpty()
        ? QString()
        : tr("上次自动清洗：%1").arg(lastRepair));
    m_lastRepair->setVisible(!lastRepair.isEmpty());
}

void QualityDashboardDock::updateHeader(const IssueSnapshot &current,
                                        const IssueSnapshot &before,
                                        bool hasBefore)
{
    const QString file = m_ctrl->sourceFileName().isEmpty() ? tr("尚未选择文件")
                                                            : m_ctrl->sourceFileName();
    QString status;
    if (m_ctrl->busy())
        status = tr("检查进行中");
    else if (current.complete())
        status = tr("问题检测已完成");
    else if (current.valid)
        status = tr("部分检查已完成");
    else
        status = hasBefore ? tr("等待修复后复查") : tr("等待检查");

    m_header->setText(tr("<b>%1</b><br/>%2 · 当前问题 %3 · 修复前基线 %4")
                          .arg(file.toHtmlEscaped(), status,
                               current.valid ? countText(current.totalIssues()) : QStringLiteral("—"),
                               hasBefore ? tr("已记录") : tr("未建立")));
    m_header->setTextFormat(Qt::RichText);
}

void QualityDashboardDock::updateComparisonTable(const IssueSnapshot &before,
                                                 bool hasBefore,
                                                 const IssueSnapshot &current,
                                                 bool hasCurrent)
{
    const QString labels[] = { tr("问题总数"), tr("确认断链"), tr("待确认悬挂"),
                               tr("孤立节点"), tr("重复节点组"), tr("道路缺名"),
                               tr("单行待核实") };
    const auto valueAt = [](const IssueSnapshot &issues, int row) {
        switch (row) {
        case 0: return issues.totalIssues();
        case 1: return issues.confirmedDangling;
        case 2: return issues.unconfirmedDangling;
        case 3: return issues.isolatedNodes;
        case 4: return issues.duplicateGroups;
        case 5: return issues.missingRoadNames;
        case 6: return issues.onewayIssues;
        default: return qint64(0);
        }
    };

    for (int row = 0; row < 7; ++row) {
        m_table->setItem(row, 0, new QTableWidgetItem(labels[row]));
        const qint64 beforeValue = valueAt(before, row);
        const qint64 currentValue = valueAt(current, row);
        m_table->setItem(row, 1, centeredItem(hasBefore ? countText(beforeValue) : QStringLiteral("—")));
        m_table->setItem(row, 2, centeredItem(hasCurrent ? countText(currentValue) : QStringLiteral("—")));
        m_table->setItem(row, 3, centeredItem(hasBefore && hasCurrent
                                                  ? deltaText(beforeValue, currentValue)
                                                  : QStringLiteral("—")));
    }
    m_table->resizeRowsToContents();
    int height = m_table->horizontalHeader()->height();
    for (int row = 0; row < m_table->rowCount(); ++row)
        height += m_table->rowHeight(row);
    m_table->setMinimumHeight(std::max(190, height + 4));
}

} // namespace app
