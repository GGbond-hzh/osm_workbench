#include "allchecksdock.h"
#include "appcontroller.h"
#include <QHeaderView>
#include <QLabel>
#include <QPushButton>
#include <QTableWidget>
#include <QVBoxLayout>

namespace app {
AllChecksDock::AllChecksDock(AppController *ctrl, QWidget *parent)
    : QDockWidget(tr("六项检查总览"), parent), m_ctrl(ctrl)
{
    setObjectName(QStringLiteral("AllChecksDock")); setMinimumWidth(320);
    auto *body = new QWidget(this); auto *layout = new QVBoxLayout(body);
    m_summary = new QLabel(body); m_summary->setObjectName(QStringLiteral("AllChecksSummary"));
    m_summary->setWordWrap(true); m_summary->setTextFormat(Qt::PlainText);
    m_summary->setTextInteractionFlags(Qt::TextSelectableByMouse); layout->addWidget(m_summary);
    m_run = new QPushButton(tr("一键运行六项检查"), body); m_run->setObjectName(QStringLiteral("RunAllChecks"));
    m_run->setToolTip(tr("一次运行悬挂边、孤立节点、重复节点、道路名称、道路等级、单行标识六项检查，复用已有结果和最近解析数据。"));
    connect(m_run, &QPushButton::clicked, this, &AllChecksDock::runRequested); layout->addWidget(m_run);
    m_table = new QTableWidget(6, 4, body); m_table->setObjectName(QStringLiteral("AllChecksResults"));
    m_table->setHorizontalHeaderLabels({tr("检查项"), tr("结果数"), tr("状态"), tr("明细")});
    m_table->verticalHeader()->hide(); m_table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_table->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_table->horizontalHeader()->setSectionResizeMode(0, QHeaderView::Stretch);
    m_table->setColumnWidth(1, 68); m_table->setColumnWidth(2, 72); m_table->setColumnWidth(3, 64);
    layout->addWidget(m_table, 1);
    auto *hint = new QLabel(tr("针对当前选中的文件图层，不合并其他文件。结果只作核实和补全建议，不修改源文件。点击“查看”进入右侧明细，双击明细可定位。应用编辑后重新运行检测；外部源文件更新后需重新加载。"), body);
    hint->setToolTip(hint->text());
    hint->setText(tr("点击“查看”定位或编辑问题；应用修改后可复检。"));
    hint->setWordWrap(true); layout->addWidget(hint);
    connect(m_table, &QTableWidget::cellDoubleClicked, this, [this](int row) {
        if (row >= 0 && row < 6 && m_table->item(row, 0)->data(Qt::UserRole).toBool()) emit detailsRequested(row);
    });
    setWidget(body); refresh();
}
void AllChecksDock::updateSummary()
{
    const auto *topology = m_ctrl->topologyReport(); const auto attributes = m_ctrl->attributeReport();
    QString text = tr("文件：%1").arg(m_ctrl->sourceFileName().isEmpty() ? tr("尚未选择") : m_ctrl->sourceFileName());
    if (m_ctrl->busy()) text += tr("\n%1… %2%").arg(m_ctrl->taskPhase()).arg(m_ctrl->progress());
    else if (topology && attributes) text += tr("\n六项检查已完成。上次一键用时 %1 ms。").arg(m_ctrl->allChecksElapsedMs(), 0, 'f', 0);
    else text += tr("\n点击按钮一次完成六项检查，已完成的项目会直接复用。");
    if (topology) text += tr("\n悬挂边中确认断链 %1，待核实 %2；重复节点 %3 个。").arg(topology->danglingConfirmedCount)
        .arg(topology->danglingCount - topology->danglingConfirmedCount).arg(topology->duplicateNodeCount);
    m_summary->setText(text);
}
void AllChecksDock::refresh()
{
    updateSummary();
    const auto *topology = m_ctrl->topologyReport(); const auto attributes = m_ctrl->attributeReport();
    const QStringList labels = {tr("悬挂边检测"), tr("孤立节点检测"), tr("重复节点检测"), tr("名称缺失检测"), tr("道路等级推断"), tr("单行标识校验")};
    for (int i = 0; i < 6; ++i) {
        const bool ready = i < 3 ? topology != nullptr : attributes != nullptr;
        qint64 count = 0;
        if (ready) count = i == 0 ? topology->danglingCount : i == 1 ? topology->isolatedCount :
            i == 2 ? topology->duplicateGroupCount : attributes->counts[i - 3];
        auto *label = new QTableWidgetItem(labels[i]); label->setData(Qt::UserRole, ready); m_table->setItem(i, 0, label);
        m_table->setItem(i, 1, new QTableWidgetItem(!ready ? QStringLiteral("—") : QString::number(count) + (i == 2 ? tr(" 组") : QString())));
        m_table->setItem(i, 2, new QTableWidgetItem(!ready ? tr("未检查") : count ? tr("已完成") : i == 4 ? tr("无建议") : tr("未发现")));
        auto *view = new QPushButton(tr("查看"), m_table); view->setEnabled(ready && !m_ctrl->busy());
        view->setStyleSheet(QStringLiteral("QPushButton { min-width: 0px; padding: 3px 6px; }"));
        connect(view, &QPushButton::clicked, this, [this, i] { emit detailsRequested(i); }); m_table->setCellWidget(i, 3, view);
    }
    m_table->resizeRowsToContents(); m_run->setEnabled(!m_ctrl->busy() && m_ctrl->hasStats());
}
}
