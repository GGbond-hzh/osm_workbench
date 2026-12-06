// ============================================================================
// topologydock.cpp —— 拓扑检查结果面板实现
// 所属：src/app/ui/docks（osm_workbench 可执行目标）
//
// 作用：装配摘要行 + 三标签页表格 + 导出按钮，维护空态/内容态切换与列宽策略，
//       把双击行翻译成「画布定位」请求。
// 思路：列宽按类型分别对待——经纬度与 id 列用 ResizeToContents（内容定宽，
//       永远不会截断数字），文本列弹性伸缩。重复节点的「同组其余节点」是唯一
//       例外：一个组可能几十个 id，交给 ResizeToContents 会把经纬度挤出屏幕，
//       因此给它固定宽度，超长部分由视图自动省略号收尾（完整值在 tooltip 里）。
//       颜色一律取主题，不自绘委托：待确认行的弱化色由模型的 ForegroundRole
//       提供，视图重绘时重新取值，主题切换只需重绘视口。
// 调用：MainWindow 装配；refresh()/clear() 由 MainWindow 在报告变化时调用。
// ============================================================================

#include "topologydock.h"

#include "appcontroller.h"
#include "topologyissuemodel.h"
#include "ui/formatutils.h"
#include "ui/thememanager.h"
#include <QComboBox>
#include <QSortFilterProxyModel>

#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QPushButton>
#include <QStackedWidget>
#include <QTabWidget>
#include <QTableView>
#include <QVBoxLayout>
#include <QToolButton>
#include <QItemSelectionModel>

namespace app {

namespace {

// 下面这些列号与 topologyissuemodel.cpp 里的三个列枚举一一对应。放在这里而不是
// 让模型再导出一套公开枚举：视图的列宽策略只是「怎么摆好看」，模型没必要为它
// 把内部列序变成公开契约。
//
// 悬挂边：路径 ID / 端点 / 经度 / 纬度 / 判定
constexpr int kDanglingWayIdColumn = 0;
constexpr int kDanglingEndColumn = 1;
constexpr int kDanglingLonColumn = 2;
constexpr int kDanglingLatColumn = 3;
constexpr int kDanglingVerdictColumn = 4;
// 孤立节点：节点 ID / 经度 / 纬度 / 说明
constexpr int kIsolatedNodeIdColumn = 0;
constexpr int kIsolatedLonColumn = 1;
constexpr int kIsolatedLatColumn = 2;
constexpr int kIsolatedDetailColumn = 3;
// 重复节点：代表 ID / 经度 / 纬度 / 同组其余节点
constexpr int kDuplicateGroupIdColumn = 0;
constexpr int kDuplicateLonColumn = 1;
constexpr int kDuplicateLatColumn = 2;
constexpr int kDuplicateMembersColumn = 3;

// 列宽全部定量分配，不留 ResizeToContents 的列。右侧是六个面板堆叠的标签页，
// 份额本来就窄（约 340 逻辑像素），而 ResizeToContents 会按最长内容撑宽——
// 实测「10, 11, 12」这种 id 列表和「114.320000」这种坐标一撑，末列就被挤出
// 可视区，而末列恰好是每类问题最该看的那一列（判定 / 说明 / 同组节点）。
// 因此：id 与坐标列定宽，文本列排在最后并吃掉剩余宽度。
constexpr int kIdWidth = 56;
constexpr int kEndpointsWidth = 56;
// 84 是「114.320000」（10 字符）加内边距的实测宽度（80 会把末位省略成
// 「114.3200…」）。三列定宽加起来 280，剩下的都给末列，所以末列的判定词
// 用两字短词，见 topologyissuemodel.cpp。
constexpr int kCoordinateWidth = 84;

} // namespace

TopologyDock::TopologyDock(AppController *ctrl, QWidget *parent)
    : QDockWidget(tr("拓扑检查"), parent)
    , m_ctrl(ctrl)
{
    setObjectName(QStringLiteral("TopologyDock"));
    setAllowedAreas(Qt::AllDockWidgetAreas);

    m_emptyLabel =
        new QLabel(tr("尚无拓扑检查结果\n解析文件后，用「工具 → 数据清洗与质检（作业2）」"
                      "发起检查"),
                   this);
    m_emptyLabel->setAlignment(Qt::AlignCenter);
    m_emptyLabel->setWordWrap(true);
    m_emptyLabel->setEnabled(false); // 用禁用态文字色表达「空」，不硬编码颜色

    // ---- 内容态 ----
    m_summaryLabel = new QLabel(this);
    m_summaryLabel->setWordWrap(true);
    m_summaryLabel->setTextInteractionFlags(Qt::TextSelectableByMouse);

    m_tabs = new QTabWidget(this);
    m_tabs->setObjectName(QStringLiteral("TopologyTabs"));
    m_danglingView = createPage(osm::qa::IssueType::DanglingEdge, &m_danglingModel);
    m_isolatedView = createPage(osm::qa::IssueType::IsolatedNode, &m_isolatedModel);
    m_duplicateView = createPage(osm::qa::IssueType::DuplicateNode, &m_duplicateModel);
    m_tabs->addTab(m_danglingView, tr("悬挂边"));
    m_tabs->addTab(m_isolatedView, tr("孤立节点"));
    m_tabs->addTab(m_duplicateView, tr("重复节点"));
    auto *filters = new QHBoxLayout;
    m_verdict = new QComboBox(this);
    m_verdict->setObjectName(QStringLiteral("TopologyVerdictFilter"));
    m_verdict->setAccessibleName(tr("悬挂边判定"));
    m_verdict->addItem(tr("全部判定"), QString());
    m_verdict->addItem(tr("确认断链"), QStringLiteral("true"));
    m_verdict->addItem(tr("待确认"), QStringLiteral("false"));
    filters->addWidget(m_verdict);
    m_filterCount = new QLabel(this);
    m_filterCount->setObjectName(QStringLiteral("TopologyFilterCount"));
    filters->addWidget(m_filterCount, 1);
    connect(m_verdict, &QComboBox::currentIndexChanged, this, [this] {
        m_danglingFilter->setFilterFixedString(m_verdict->currentData().toString());
        emit issuePreviewCleared();
        updateFilterCount();
        updateSelectionActions();
    });

    auto *exportButton = new QPushButton(tr("导出清单…"), this);
    m_export = exportButton;
    exportButton->setToolTip(tr("把当前问题清单导出为 CSV（UTF-8，Excel 可直接打开）"));
    connect(exportButton, &QPushButton::clicked, this, &TopologyDock::exportRequested);

    auto *buttonRow = new QHBoxLayout;
    buttonRow->addWidget(exportButton);
    m_locate = new QToolButton(this); m_locate->setText(tr("定位"));
    m_locate->setObjectName(QStringLiteral("LocateTopologyIssue")); buttonRow->addWidget(m_locate);
    connect(m_locate, &QToolButton::clicked, this, [this] {
        const int type = m_tabs->currentIndex();
        auto *view = type == 0 ? m_danglingView : type == 1 ? m_isolatedView : m_duplicateView;
        auto *model = type == 0 ? m_danglingModel : type == 1 ? m_isolatedModel : m_duplicateModel;
        activateRow(model, view->currentIndex());
    });
    auto *edit = new QPushButton(tr("编辑选中问题"),this);edit->setObjectName("EditTopologyIssue");buttonRow->addWidget(edit);
    m_edit = edit;
    connect(edit,&QPushButton::clicked,this,[this] {
        const int type=m_tabs->currentIndex();
        const auto *view=type==0?m_danglingView:type==1?m_isolatedView:m_duplicateView;
        const auto *model=type==0?m_danglingModel:type==1?m_isolatedModel:m_duplicateModel;
        const auto index=view->currentIndex();if(!index.isValid())return;
        const auto sourceIndex = type == 0 ? m_danglingFilter->mapToSource(index) : index;
        if(const auto *issue=model->issueAt(sourceIndex.row())) emit editFeatureRequested(type==0?1:0,issue->id);
    });
    buttonRow->addStretch(1);
    m_recheck = new QToolButton(this); m_recheck->setText(tr("重新检查"));
    m_recheck->setObjectName(QStringLiteral("RecheckTopologyIssues")); buttonRow->addWidget(m_recheck);
    connect(m_recheck, &QToolButton::clicked, this, &TopologyDock::recheckRequested);

    m_content = new QWidget(this);
    auto *contentLayout = new QVBoxLayout(m_content);
    contentLayout->setContentsMargins(6, 6, 6, 6);
    contentLayout->setSpacing(6);
    contentLayout->addWidget(m_summaryLabel);
    contentLayout->addLayout(filters);
    contentLayout->addWidget(m_tabs, 1);

    m_stack = new QStackedWidget(this);
    m_stack->addWidget(m_emptyLabel);
    m_stack->addWidget(m_content);
    auto *shell = new QWidget(this); auto *shellLayout = new QVBoxLayout(shell);
    shellLayout->setContentsMargins(4, 4, 4, 4);
    shellLayout->addWidget(m_stack, 1); shellLayout->addLayout(buttonRow);
    setWidget(shell);

    // 表格文字（含待确认行的弱化色）随主题变化，重绘视口即可重新取色
    for (QTableView *view : { m_danglingView, m_isolatedView, m_duplicateView }) {
        connect(view->selectionModel(), &QItemSelectionModel::currentRowChanged, this, &TopologyDock::updateSelectionActions);
        connect(&ThemeManager::instance(), &ThemeManager::themeChanged, view->viewport(),
                qOverload<>(&QWidget::repaint));
    }
    connect(m_tabs, &QTabWidget::currentChanged, this, [this] {
        emit issuePreviewCleared();
        updateFilterCount();
        updateSelectionActions();
    });
    connect(m_ctrl, &AppController::busyChanged, this, &TopologyDock::updateSelectionActions);
    connect(m_ctrl, &AppController::statsChanged, this, &TopologyDock::updateSelectionActions);

    refresh();
}

QTableView *TopologyDock::createPage(osm::qa::IssueType type, TopologyIssueModel **modelOut)
{
    auto *model = new TopologyIssueModel(type, this);
    *modelOut = model;

    auto *view = new QTableView(this);
    view->setObjectName(QStringLiteral("TopologyResults%1").arg(static_cast<int>(type)));
    if (type == osm::qa::IssueType::DanglingEdge) {
        m_danglingFilter = new QSortFilterProxyModel(view);
        m_danglingFilter->setSourceModel(model);
        m_danglingFilter->setFilterRole(TopologyIssueModel::ConfirmedRole);
        view->setModel(m_danglingFilter);
    } else {
        view->setModel(model);
    }
    view->setSelectionBehavior(QAbstractItemView::SelectRows);
    view->setSelectionMode(QAbstractItemView::SingleSelection);
    view->setEditTriggers(QAbstractItemView::NoEditTriggers);
    view->setAlternatingRowColors(false);
    view->setShowGrid(false);
    view->setFrameShape(QFrame::NoFrame);
    view->setWordWrap(false);
    view->verticalHeader()->setVisible(false);
    view->verticalHeader()->setDefaultSectionSize(qMax(22, view->fontMetrics().height() + 10));
    view->horizontalHeader()->setHighlightSections(false);

    // 列宽策略见文件头常量处的说明：三类问题都是「定宽的 id/坐标列 + 末列
    // 吃掉剩余宽度」，且末列正是该类型最该看的那一列。
    QHeaderView *header = view->horizontalHeader();
    header->setSectionResizeMode(QHeaderView::Fixed);
    header->setStretchLastSection(false);
    const auto fixWidth = [header, view](int column, int width) {
        width = qMax(width, view->fontMetrics().horizontalAdvance(width == kCoordinateWidth ? QStringLiteral("114.320000") : QStringLiteral("-1234567")) + 16);
        header->resizeSection(column, width);
    };

    switch (type) {
    case osm::qa::IssueType::DanglingEdge:
        fixWidth(kDanglingWayIdColumn, kIdWidth);
        fixWidth(kDanglingEndColumn, kEndpointsWidth);
        fixWidth(kDanglingLonColumn, kCoordinateWidth);
        fixWidth(kDanglingLatColumn, kCoordinateWidth);
        header->setSectionResizeMode(kDanglingVerdictColumn, QHeaderView::Stretch);
        break;
    case osm::qa::IssueType::IsolatedNode:
        fixWidth(kIsolatedNodeIdColumn, kIdWidth);
        fixWidth(kIsolatedLonColumn, kCoordinateWidth);
        fixWidth(kIsolatedLatColumn, kCoordinateWidth);
        header->setSectionResizeMode(kIsolatedDetailColumn, QHeaderView::Stretch);
        break;
    case osm::qa::IssueType::DuplicateNode:
        fixWidth(kDuplicateGroupIdColumn, kIdWidth);
        fixWidth(kDuplicateLonColumn, kCoordinateWidth);
        fixWidth(kDuplicateLatColumn, kCoordinateWidth);
        header->setSectionResizeMode(kDuplicateMembersColumn, QHeaderView::Stretch);
        break;
    }

    connect(view, &QTableView::doubleClicked, this, [this, model](const QModelIndex &index) {
        activateRow(model, index);
    });
    connect(view, &QTableView::clicked, this, [this, model](const QModelIndex &index) {
        activateRow(model, index, false);
    });
    return view;
}

void TopologyDock::refresh()
{
    const osm::qa::TopologyReport *report = m_ctrl->topologyReport();
    if (!report) {
        clear();
        return;
    }

    m_danglingModel->setReport(report);
    m_isolatedModel->setReport(report);
    m_duplicateModel->setReport(report);
    m_summaryLabel->setText(m_ctrl->topologySummaryText());
    updateTabTitles();
    updateFilterCount();

    m_stack->setCurrentWidget(m_content);
    updateSelectionActions();
}

void TopologyDock::clear()
{
    m_emptyLabel->setText(tr("尚无拓扑检查结果。\n选中文件后可运行检查。"));
    m_danglingModel->setReport(nullptr);
    m_isolatedModel->setReport(nullptr);
    m_duplicateModel->setReport(nullptr);
    m_summaryLabel->clear();
    updateTabTitles();
    updateFilterCount();
    m_stack->setCurrentWidget(m_emptyLabel);
    emit issuePreviewCleared();
    updateSelectionActions();
}

void TopologyDock::markStale()
{
    clear();
    m_emptyLabel->setText(tr("工作区已修改，旧检查结果已失效。\n点击“重新检查”，使用当前工作区数据复检。"));
}

void TopologyDock::updateSelectionActions()
{
    const int type = m_tabs->currentIndex();
    const auto *view = type == 0 ? m_danglingView : type == 1 ? m_isolatedView : m_duplicateView;
    const bool selected = !m_ctrl->busy() && view->currentIndex().isValid() && m_ctrl->topologyReport();
    m_edit->setEnabled(selected); m_locate->setEnabled(selected);
    m_export->setEnabled(!m_ctrl->busy() && m_ctrl->topologyReport());
    m_recheck->setEnabled(!m_ctrl->busy() && m_ctrl->hasStats());
}

void TopologyDock::showIssueType(osm::qa::IssueType type)
{
    switch (type) {
    case osm::qa::IssueType::DanglingEdge:
        m_tabs->setCurrentWidget(m_danglingView);
        break;
    case osm::qa::IssueType::IsolatedNode:
        m_tabs->setCurrentWidget(m_isolatedView);
        break;
    case osm::qa::IssueType::DuplicateNode:
        m_tabs->setCurrentWidget(m_duplicateView);
        break;
    }
}

void TopologyDock::updateTabTitles()
{
    const osm::qa::TopologyReport *report = m_ctrl->topologyReport();
    const auto title = [report](const QString &name, osm::qa::IssueType type) {
        if (!report)
            return name;
        return QStringLiteral("%1（%2）").arg(name).arg(report->count(type));
    };
    m_tabs->setTabText(0, title(tr("悬挂边"), osm::qa::IssueType::DanglingEdge));
    m_tabs->setTabText(1, title(tr("孤立节点"), osm::qa::IssueType::IsolatedNode));
    m_tabs->setTabText(2, title(tr("重复节点"), osm::qa::IssueType::DuplicateNode));
}

void TopologyDock::updateFilterCount()
{
    const int tab = m_tabs->currentIndex();
    m_verdict->setVisible(tab == 0);
    const auto *report = m_ctrl->topologyReport();
    if (!report || tab < 0) {
        m_filterCount->clear();
        return;
    }
    const auto *view = tab == 0 ? m_danglingView : tab == 1 ? m_isolatedView : m_duplicateView;
    const auto *source = tab == 0 ? m_danglingModel : tab == 1 ? m_isolatedModel : m_duplicateModel;
    const qint64 total = report->count(source->issueType());
    m_filterCount->setText(tr("显示 %1 / 共 %2 条%3")
        .arg(formatCount(view->model()->rowCount()), formatCount(total),
             source->rowCount() < total ? tr("（明细截断）") : QString()));
}

void TopologyDock::activateRow(TopologyIssueModel *model, const QModelIndex &index, bool zoom)
{
    const auto sourceIndex = model == m_danglingModel ? m_danglingFilter->mapToSource(index) : index;
    const osm::qa::TopologyIssue *issue = model->issueAt(sourceIndex.row());
    if (!issue)
        return;

    QString label;
    switch (issue->type) {
    case osm::qa::IssueType::DanglingEdge:
        label = tr("路径 %1 的悬挂端点").arg(issue->id);
        break;
    case osm::qa::IssueType::IsolatedNode:
        label = tr("孤立节点 %1").arg(issue->id);
        break;
    case osm::qa::IssueType::DuplicateNode:
        label = tr("重复节点组 %1").arg(issue->id);
        break;
    }
    if (zoom)
        emit issueActivated(issue->lon, issue->lat, label);
    else
        emit issuePreviewRequested(issue->lon, issue->lat, label);
}

} // namespace app
