#include "attributedock.h"
#include "ui/formatutils.h"
#include <QAbstractTableModel>
#include <QColor>
#include <QComboBox>
#include <QFileInfo>
#include <QHeaderView>
#include <QItemSelectionModel>
#include <QLabel>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSortFilterProxyModel>
#include <QTableView>
#include <QTabWidget>
#include <QVBoxLayout>
#include <QHBoxLayout>
#include <QToolButton>

namespace app {
class AttributeResultModel : public QAbstractTableModel
{
public:
    static constexpr int SeverityRole = Qt::UserRole + 1;
    AttributeResultModel(int type, QObject *parent) : QAbstractTableModel(parent), m_type(type) {}
    void setReport(std::shared_ptr<const osm::qa::AttributeReport> report) {
        beginResetModel(); m_report = std::move(report); endResetModel();
    }
    const osm::qa::AttributeIssue *issue(int row) const {
        return !m_report || row < 0 || row >= m_report->details[m_type].size() ? nullptr : &m_report->details[m_type][row];
    }
    int rowCount(const QModelIndex &parent = {}) const override {
        return parent.isValid() || !m_report ? 0 : int(m_report->details[m_type].size());
    }
    qint64 total() const { return m_report ? m_report->counts[m_type] : 0; }
    bool hasReport() const { return bool(m_report); }
    int columnCount(const QModelIndex &parent = {}) const override { return parent.isValid() ? 0 : 11; }
    QVariant headerData(int section, Qt::Orientation orientation, int role) const override {
        if (role != Qt::DisplayRole) return {};
        if (orientation == Qt::Vertical) return section + 1;
        const QStringList labels = {tr("路径 ID"), tr("级别"), tr("当前属性"), tr("建议 / 候选等级"), tr("参考置信度"),
            tr("分析依据"), tr("起点 ID"), tr("终点 ID"), tr("起点经纬度"), tr("终点经纬度"), tr("冲突节点 ID")};
        return labels.value(logicalColumn(section));
    }
    QVariant data(const QModelIndex &index, int role) const override {
        const auto *item = issue(index.row());
        if (!index.isValid() || !item) return {};
        if (role == SeverityRole) return int(item->severity);
        if (role == Qt::ForegroundRole) {
            if (item->severity == osm::qa::AttributeSeverity::Error) return QColor("#e76f51");
            if (item->severity == osm::qa::AttributeSeverity::Warning) return QColor("#c68a00");
            return {};
        }
        if (role != Qt::DisplayRole && role != Qt::ToolTipRole) return {};
        switch (logicalColumn(index.column())) {
        case 0: return QString::number(item->wayId);
        case 1: return osm::qa::attributeSeverityName(item->severity);
        case 2: return item->current;
        case 3: return item->suggestion;
        case 4: return item->confidence < 0 ? QStringLiteral("—") : QStringLiteral("%1%（启发式）").arg(item->confidence * 100, 0, 'f', 0);
        case 5: return item->reason;
        case 6: return QString::number(item->firstNode);
        case 7: return QString::number(item->lastNode);
        case 8: return item->startValid ? QStringLiteral("%1, %2").arg(item->startLon, 0, 'f', 7).arg(item->startLat, 0, 'f', 7) : tr("坐标缺失");
        case 9: return item->endValid ? QStringLiteral("%1, %2").arg(item->endLon, 0, 'f', 7).arg(item->endLat, 0, 'f', 7) : tr("坐标缺失");
        case 10: return item->relatedNode ? QString::number(item->relatedNode) : QStringLiteral("—");
        }
        return {};
    }
private:
    int logicalColumn(int column) const {
        static constexpr std::array<int, 11> inferenceColumns = {0, 3, 4, 2, 1, 5, 6, 7, 8, 9, 10};
        return m_type == 1 && column >= 0 && column < 11 ? inferenceColumns[column] : column;
    }
    int m_type;
    std::shared_ptr<const osm::qa::AttributeReport> m_report;
};

AttributeDock::AttributeDock(QWidget *parent) : QDockWidget(tr("道路属性分析"), parent)
{
    setObjectName(QStringLiteral("AttributeDock")); setMinimumWidth(320);
    auto *body = new QWidget(this); auto *layout = new QVBoxLayout(body);
    m_summary = new QLabel(body); m_summary->setObjectName(QStringLiteral("AttributeSummary"));
    m_summary->setTextFormat(Qt::PlainText); m_summary->setWordWrap(true); m_summary->setTextInteractionFlags(Qt::TextSelectableByMouse);
    layout->addWidget(m_summary);
    auto *filters = new QHBoxLayout;
    m_severity = new QComboBox(body);
    m_severity->setObjectName(QStringLiteral("AttributeSeverityFilter"));
    m_severity->setAccessibleName(tr("问题严重程度"));
    m_severity->addItem(tr("全部级别"), QString());
    for (auto severity : {osm::qa::AttributeSeverity::Error, osm::qa::AttributeSeverity::Warning,
                          osm::qa::AttributeSeverity::Info})
        m_severity->addItem(osm::qa::attributeSeverityName(severity), QString::number(int(severity)));
    filters->addWidget(m_severity);
    m_filterCount = new QLabel(body);
    m_filterCount->setObjectName(QStringLiteral("AttributeFilterCount"));
    filters->addWidget(m_filterCount, 1);
    layout->addLayout(filters);
    m_tabs = new QTabWidget(body); m_tabs->setObjectName(QStringLiteral("AttributeTabs"));
    const QStringList titles = {tr("名称检测"), tr("等级推断"), tr("单行校验")};
    for (int i = 0; i < 3; ++i) {
        auto *view = new QTableView(m_tabs); m_views[i] = view;
        view->setObjectName(QStringLiteral("AttributeResults%1").arg(i));
        auto *model = new AttributeResultModel(i, view); m_models[i] = model;
        auto *filter = new QSortFilterProxyModel(view); m_filters[i] = filter;
        filter->setSourceModel(model);
        filter->setFilterRole(AttributeResultModel::SeverityRole);
        view->setModel(filter); view->setSelectionBehavior(QAbstractItemView::SelectRows);
        view->setSelectionMode(QAbstractItemView::SingleSelection);
        view->setEditTriggers(QAbstractItemView::NoEditTriggers);
        view->setWordWrap(false); view->verticalHeader()->hide();
        view->verticalHeader()->setDefaultSectionSize(qMax(24, view->fontMetrics().height() + 10));
        view->horizontalHeader()->setSectionResizeMode(QHeaderView::Interactive);
        view->setColumnWidth(0, 100); view->setColumnWidth(1, 64);
        view->setColumnWidth(2, 130); view->setColumnWidth(3, 180); view->setColumnWidth(5, 400);
        if (i == 1) { view->setColumnWidth(1, 120); view->setColumnWidth(2, 100); }
        m_tabs->addTab(view, titles[i]);
        connect(view->selectionModel(), &QItemSelectionModel::currentRowChanged, this,
                [this, model, filter, i](const QModelIndex &index) {
            if (i != m_tabs->currentIndex() || !m_detail) return;
            const auto *item = model->issue(filter->mapToSource(index).row());
            if (!item) { m_detail->clear(); updateSelectionActions(); return; }
            m_detail->setPlainText(tr("路径 %1 · %2\n当前：%3\n建议：%4\n依据：%5%6")
                .arg(item->wayId).arg(osm::qa::attributeSeverityName(item->severity), item->current, item->suggestion, item->reason,
                     item->locationValid ? tr("\n单击高亮，双击缩放定位。") : tr("\n坐标缺失，无法定位。")));
            updateSelectionActions();
        });
        connect(view, &QTableView::doubleClicked, this, [this, i](const QModelIndex &index) {
            activateRow(i, index, true);
        });
        connect(view, &QTableView::clicked, this, [this, i](const QModelIndex &index) {
            activateRow(i, index, false);
        });
    }
    layout->addWidget(m_tabs, 1);
    m_detail = new QPlainTextEdit(body); m_detail->setObjectName(QStringLiteral("AttributeDetail"));
    m_detail->setReadOnly(true); m_detail->setMinimumHeight(64); m_detail->setMaximumHeight(110);
    m_detail->setPlaceholderText(tr("选中一行查看完整建议与分析依据；双击可定位。"));
    layout->addWidget(m_detail);
    auto *actions = new QHBoxLayout;
    m_locate = new QToolButton(body); m_locate->setText(tr("定位")); m_locate->setObjectName(QStringLiteral("LocateAttributeIssue"));
    actions->addWidget(m_locate);
    connect(m_locate, &QToolButton::clicked, this, [this] {
        const int type = m_tabs->currentIndex(); if (type < 0) return;
        activateRow(type, m_views[type]->currentIndex(), true);
    });
    auto *edit = new QPushButton(tr("编辑选中问题"),body);edit->setObjectName("EditAttributeIssue");actions->addWidget(edit);
    m_edit = edit;
    actions->addStretch();
    m_recheck = new QToolButton(body); m_recheck->setText(tr("重新检查"));
    m_recheck->setObjectName(QStringLiteral("RecheckAttributeIssues")); actions->addWidget(m_recheck);
    connect(m_recheck, &QToolButton::clicked, this, &AttributeDock::recheckRequested);
    layout->addLayout(actions);
    connect(edit,&QPushButton::clicked,this,[this] {
        if (const auto *issue = currentIssue()) emit editFeatureRequested(1, issue->wayId);
    });
    setWidget(body);
    connect(m_tabs, &QTabWidget::currentChanged, this, [this](int index) {
        m_detail->clear();
        if (index >= 0 && m_filters[index]->rowCount()) {
            m_views[index]->setCurrentIndex(QModelIndex());
            m_views[index]->selectRow(0);
        }
        emit issuePreviewCleared();
        updateFilterCount();
        updateSelectionActions();
    });
    connect(m_severity, &QComboBox::currentIndexChanged, this, [this] {
        for (auto *filter : m_filters)
            filter->setFilterFixedString(m_severity->currentData().toString());
        emit issuePreviewCleared();
        updateFilterCount();
        updateSelectionActions();
    });
    setReport({}, {});
}
void AttributeDock::setReport(std::shared_ptr<const osm::qa::AttributeReport> report, const QString &source, double elapsed)
{
    m_detail->clear();
    const QStringList titles = {tr("名称检测"), tr("等级推断"), tr("单行校验")};
    for (int i = 0; i < 3; ++i) {
        m_models[i]->setReport(report);
        m_tabs->setTabText(i, report ? tr("%1 (%2)").arg(titles[i]).arg(report->counts[i]) : titles[i]);
    }
    updateFilterCount();
    emit issuePreviewCleared();
    if (!report) { m_summary->setToolTip(QString()); m_summary->setText(tr("尚无属性分析结果。选中文件后，可从工具箱运行检查。")); updateSelectionActions(); return; }
    QString summary = tr("文件：%1\n名称问题 %2 · 等级建议 %3 · 单行待核实 %4\n扫描路径 %5；名称检查 %6 / 单行检查 %7；总耗时 %8 ms。")
        .arg(QFileInfo(source).fileName()).arg(report->counts[0]).arg(report->counts[1]).arg(report->counts[2])
        .arg(report->scannedWays).arg(report->nameChecked).arg(report->onewayChecked).arg(elapsed, 0, 'f', 0);
    for (int i = 0; i < 3; ++i) if (report->truncated[i])
        summary += tr("\n%1 明细仅保留前 %2 条，计数仍为全量。").arg(titles[i]).arg(report->details[i].size());
    if (report->counts[0] + report->counts[1] + report->counts[2] == 0)
        summary += tr("\n未发现符合规则的问题或需要推断的对象。");
    m_summary->setToolTip(summary);
    m_summary->setText(tr("%1\n名称问题 %2 · 等级建议 %3 · 单行待核实 %4%5")
        .arg(QFileInfo(source).fileName()).arg(report->counts[0]).arg(report->counts[1]).arg(report->counts[2])
        .arg((report->truncated[0] || report->truncated[1] || report->truncated[2]) ? tr("（明细已截断）") : QString()));
    const int current = m_tabs->currentIndex();
    if (current >= 0 && m_filters[current]->rowCount()) m_views[current]->selectRow(0);
    updateSelectionActions();
}
void AttributeDock::setWorkflowState(bool busy, bool canCheck)
{
    m_busy = busy; m_canCheck = canCheck; updateSelectionActions();
}
void AttributeDock::updateSelectionActions()
{
    if (!m_edit) return;
    const auto *issue = currentIssue();
    m_edit->setEnabled(!m_busy && issue); m_locate->setEnabled(!m_busy && issue && issue->locationValid);
    m_recheck->setEnabled(!m_busy && m_canCheck);
}
void AttributeDock::markStale()
{
    setReport({}, {});
    m_summary->setText(tr("工作区已修改，旧检查结果已失效。点击“重新检查”刷新结果。"));
}
const osm::qa::AttributeIssue *AttributeDock::currentIssue() const
{
    const int type = m_tabs->currentIndex();
    return type < 0 ? nullptr : m_models[type]->issue(m_filters[type]->mapToSource(m_views[type]->currentIndex()).row());
}

void AttributeDock::activateRow(int type, const QModelIndex &index, bool zoom)
{
    const auto *issue = m_models[type]->issue(m_filters[type]->mapToSource(index).row());
    if (!issue || !issue->locationValid) {
        emit issuePreviewCleared();
        return;
    }
    const QString label = tr("属性分析：路径 %1").arg(issue->wayId);
    if (zoom)
        emit issueActivated(issue->lon, issue->lat, label);
    else
        emit issuePreviewRequested(issue->lon, issue->lat, label);
}

void AttributeDock::updateFilterCount()
{
    const int type = m_tabs->currentIndex();
    const bool hasReport = type >= 0 && m_models[type]->hasReport();
    m_severity->setEnabled(hasReport);
    if (!hasReport) {
        m_filterCount->clear();
        return;
    }
    const qint64 total = m_models[type]->total();
    m_filterCount->setText(tr("显示 %1 / 共 %2 条%3")
        .arg(formatCount(m_filters[type]->rowCount()), formatCount(total),
             m_models[type]->rowCount() < total ? tr("（明细截断）") : QString()));
}
void AttributeDock::showType(osm::qa::AttributeType type) { m_tabs->setCurrentIndex(int(type)); }
void AttributeDock::showRunning(const QString &source)
{
    setReport({}, {});
    m_summary->setText(tr("正在分析 %1：后台完整读取数据并检查名称、等级和单行标识，可使用“取消任务”取消。")
                          .arg(QFileInfo(source).fileName()));
}
}
