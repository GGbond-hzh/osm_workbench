// ============================================================================
// qualitydashboarddock.cpp —— 数据质量仪表盘装配与数据刷新
// 所属：src/app/ui/docks（osm_workbench 可执行目标）
// ============================================================================

#include "qualitydashboarddock.h"

#include "appcontroller.h"
#include "ui/widgets/qualitycharts.h"
#include "ui/widgets/collapsiblesection.h"
#include <QBoxLayout>
#include <QGridLayout>
#include <QResizeEvent>
#include "algo/qa/qualityreport.h"
#include "algo/qa/qualityevidence.h"

#include <QAbstractItemView>
#include <QFrame>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDoubleSpinBox>
#include <QFormLayout>
#include <QLineEdit>
#include <QFileDialog>
#include <QFileInfo>
#include <QMessageBox>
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
    setMinimumWidth(360);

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

    auto *chartsRow = new QBoxLayout(QBoxLayout::LeftToRight);
    m_chartsRow = chartsRow;
    chartsRow->setSpacing(7);
    m_ring = new QualityScoreRing(m_content);
    m_radar = new QualityRadarChart(m_content);
    chartsRow->addWidget(m_ring, 1);
    chartsRow->addWidget(m_radar, 1);
    contentLayout->addLayout(chartsRow);

    m_scoreTable = new QTableWidget(5, 4, m_content);
    m_scoreTable->setObjectName(QStringLiteral("QualityScoresTable"));
    m_scoreTable->setHorizontalHeaderLabels({tr("质量维度"), tr("首次评分"), tr("当前"), tr("变化")});
    m_scoreTable->verticalHeader()->hide();
    m_scoreTable->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_scoreTable->horizontalHeader()->setSectionResizeMode(QHeaderView::Stretch);
    m_scoreTable->setMinimumHeight(185);
    contentLayout->addWidget(m_scoreTable);

    m_nextStep = new QLabel(m_content);
    m_nextStep->setObjectName(QStringLiteral("QualityNextStep"));
    m_nextStep->setWordWrap(true); contentLayout->addWidget(m_nextStep);
    auto *notice = new QLabel(tr("规则参考评分 · 实地准确性未核验；N/A 表示缺少适用数据。"), m_content);
    notice->setWordWrap(true); notice->setObjectName(QStringLiteral("QualityAssessmentNotice"));
    contentLayout->addWidget(notice);
    auto *comparisonContent = new QWidget(m_content);
    auto *comparisonLayout = new QVBoxLayout(comparisonContent);
    comparisonLayout->setContentsMargins(0, 0, 0, 0);
    auto *evidenceContent = new QWidget(m_content);
    auto *evidenceLayout = new QVBoxLayout(evidenceContent);
    evidenceLayout->setContentsMargins(0, 0, 0, 0);
    m_issues = new IssueDistributionChart(comparisonContent);
    comparisonLayout->addWidget(m_issues);

    m_comparison = new BeforeAfterChart(m_content);
    comparisonLayout->addWidget(m_comparison);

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
    comparisonLayout->addWidget(m_table);

    contentLayout->addWidget(collapsibleSection(tr("问题分布与修复对比"), QStringLiteral("QualityComparisonDetails"), comparisonContent, m_content));
    m_explanation = new QLabel(m_content);
    m_explanation->setTextFormat(Qt::PlainText);
    m_explanation->setWordWrap(true);
    m_explanation->setTextInteractionFlags(Qt::TextSelectableByMouse);
    m_explanation->setObjectName(QStringLiteral("QualityScoreExplanation"));
    evidenceLayout->addWidget(m_explanation);

    m_lastRepair = new QLabel(m_content);
    m_lastRepair->setObjectName(QStringLiteral("QualityRepairSummary"));
    m_lastRepair->setWordWrap(true);
    m_lastRepair->setTextInteractionFlags(Qt::TextSelectableByMouse);
    m_lastRepair->setVisible(false);
    contentLayout->addWidget(m_lastRepair);

    auto *buttons = new QGridLayout;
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
    buttons->addWidget(m_run, 0, 0);
    buttons->addWidget(m_repair, 0, 1);
    buttons->addWidget(m_focus, 1, 0);
    contentLayout->insertLayout(1, buttons);
    m_export = new QPushButton(tr("导出评分报告…"), m_content);
    m_export->setObjectName(QStringLiteral("ExportQualityReport"));
    m_export->setToolTip(tr("导出 HTML 或 JSON，包含四维得分、首次评分、扣分依据和时间覆盖率。"));
    connect(m_export, &QPushButton::clicked, this, [this] {
        if (m_ctrl->busy() || !m_ctrl->qualityReport().ok()) return;
        QString selected = tr("HTML 报告 (*.html)");
        QString path = QFileDialog::getSaveFileName(this, tr("导出质量评分报告"),
            QFileInfo(m_ctrl->filePath()).completeBaseName() + QStringLiteral("-quality.html"),
            tr("HTML 报告 (*.html);;JSON 报告 (*.json)"), &selected);
        if (path.isEmpty()) return;
        if (QFileInfo(path).suffix().isEmpty()) path += selected.contains(QStringLiteral("*.json"))
            ? QStringLiteral(".json") : QStringLiteral(".html");
        QString error;
        if (!osm::qa::saveQualityReport(path, m_ctrl->qualityReport(), m_ctrl->filePath(), m_ctrl->qualityBaseline(), &error))
            QMessageBox::warning(this, tr("报告导出失败"), error);
    });
    m_settings = new QPushButton(tr("评分方案与参数…"), m_content);
    m_settings->setObjectName(QStringLiteral("ConfigureQualityScoring"));
    connect(m_settings, &QPushButton::clicked, this, &QualityDashboardDock::configureScoring);
    buttons->addWidget(m_export, 1, 1);
    evidenceLayout->addWidget(m_settings);
    m_coverage = new QLabel(m_content);
    m_coverage->setObjectName(QStringLiteral("QualityCoverage"));
    m_coverage->setWordWrap(true); m_coverage->setTextFormat(Qt::PlainText);
    evidenceLayout->insertWidget(0, m_coverage);
    contentLayout->addWidget(collapsibleSection(tr("评分依据、参数与参照证据"), QStringLiteral("QualityEvidenceDetails"), evidenceContent, m_content));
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

void QualityDashboardDock::resizeEvent(QResizeEvent *event)
{
    QDockWidget::resizeEvent(event);
    // Stack charts on narrow screens; the existing scroll area handles height.
    if (m_chartsRow) m_chartsRow->setDirection(width() < 480 ? QBoxLayout::TopToBottom : QBoxLayout::LeftToRight);
}

void QualityDashboardDock::configureScoring()
{
    if (m_ctrl->busy() || !m_ctrl->hasStats()) return;
    QDialog dialog(this); dialog.setWindowTitle(tr("评分方案与参数"));
    dialog.setObjectName(QStringLiteral("QualityOptionsDialog"));
    auto options = m_ctrl->qualityOptions();
    auto *layout = new QVBoxLayout(&dialog);
    auto *hint = new QLabel(tr("业务模板仅调整选定类型的属性完整性；其余检查仍覆盖整份输入。\n"
        "模板是本任务的采集约定，并非 OSM 通用必填标准。修改参数会清除当前评分及首次基线。"), &dialog);
    hint->setWordWrap(true); layout->addWidget(hint);
    auto *form = new QFormLayout; layout->addLayout(form);
    auto *profile = new QComboBox(&dialog); profile->setObjectName(QStringLiteral("QualityProfile"));
    for (int i = 0; i < 4; ++i) profile->addItem(osm::qa::qualityProfileName(static_cast<osm::qa::QualityProfile>(i)));
    profile->setCurrentIndex(static_cast<int>(options.profile)); form->addRow(tr("业务属性方案"), profile);
    auto *required = new QLineEdit(options.requiredTagGroups.join(QLatin1Char(';')), &dialog);
    required->setObjectName(QStringLiteral("QualityRequiredTags"));
    required->setPlaceholderText(tr("各组用 ; 分隔，组内任选键用 | 分隔"));
    required->setEnabled(options.profile != osm::qa::QualityProfile::General);
    form->addRow(tr("必需属性组"), required);
    connect(profile, &QComboBox::currentIndexChanged, &dialog, [=](int index) {
        required->setText(osm::qa::qualityPreset(static_cast<osm::qa::QualityProfile>(index)).requiredTagGroups.join(QLatin1Char(';')));
        required->setEnabled(index != 0);
    });
    std::array<QDoubleSpinBox *, 4> weights{};
    const QStringList names{tr("完整性权重"), tr("准确性权重"), tr("一致性权重"), tr("时效性权重")};
    double sum = 0; for (double weight : options.weights) sum += weight;
    for (int i = 0; i < 4; ++i) {
        weights[i] = new QDoubleSpinBox(&dialog); weights[i]->setRange(.1, 100); weights[i]->setDecimals(1);
        weights[i]->setValue(100 * options.weights[i] / sum); weights[i]->setSuffix(QStringLiteral(" %"));
        form->addRow(names[i] + tr("（自动归一化）"), weights[i]);
    }
    const auto days = [&](double value, const QString &name) {
        auto *input = new QDoubleSpinBox(&dialog); input->setRange(.1, 365000); input->setDecimals(1);
        input->setValue(value); input->setSuffix(tr(" 天")); input->setObjectName(name); return input;
    };
    auto *half = days(options.freshnessHalfLifeDays, QStringLiteral("QualityHalfLife"));
    auto *recent = days(options.recentDays, QStringLiteral("QualityRecentDays"));
    auto *stale = days(options.staleDays, QStringLiteral("QualityStaleDays"));
    form->addRow(tr("时效评分半衰期"), half); form->addRow(tr("近期上限"), recent); form->addRow(tr("中间期上限"), stale);
    auto *evidence = new QLineEdit(options.evidenceFile, &dialog);
    evidence->setObjectName(QStringLiteral("QualityEvidenceFile"));
    evidence->setPlaceholderText(tr("可选：离线参照/提取证据清单 JSON"));
    auto *browse = new QPushButton(tr("选择…"), &dialog);
    auto *evidenceRow = new QHBoxLayout; evidenceRow->addWidget(evidence); evidenceRow->addWidget(browse);
    form->addRow(tr("外部评价证据"), evidenceRow);
    connect(browse, &QPushButton::clicked, &dialog, [&] {
        const auto path = QFileDialog::getOpenFileName(&dialog,tr("选择评价证据清单"),evidence->text(),tr("JSON 清单 (*.json)"));
        if (!path.isEmpty()) evidence->setText(path);
    });
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
    layout->addWidget(buttons); connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    connect(buttons, &QDialogButtonBox::accepted, &dialog, [&] {
        options.profile = static_cast<osm::qa::QualityProfile>(profile->currentIndex());
        options.requiredTagGroups = required->text().trimmed().isEmpty() ? QStringList{} : required->text().split(QLatin1Char(';'));
        for (int i = 0; i < 4; ++i) options.weights[i] = weights[i]->value();
        options.freshnessHalfLifeDays = half->value(); options.recentDays = recent->value(); options.staleDays = stale->value();
        options.evidenceFile = evidence->text().trimmed().isEmpty() ? QString() : QFileInfo(evidence->text().trimmed()).absoluteFilePath();
        QString error;
        if (!m_ctrl->setQualityOptions(options, &error)) { QMessageBox::warning(&dialog, tr("参数无效"), error); return; }
        dialog.accept();
    });
    dialog.exec();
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
    const auto &quality = m_ctrl->qualityReport();
    const auto baseline = m_ctrl->qualityBaseline();
    if (quality.ok() && hasCurrent) {
        m_ring->setReport(quality);
        m_radar->setReport(quality);
    } else {
        m_ring->setPlaceholder(pending);
        m_radar->setPlaceholder(pending);
    }
    for (int row = 0; row < 5; ++row) {
        const bool total = row == 4;
        const bool currentAvailable = quality.ok() && (total || quality.dimensions[row].available);
        const bool beforeAvailable = baseline.ok() && (total || baseline.dimensions[row].available);
        const double now = total ? quality.total : quality.dimensions[row].score;
        const double first = total ? baseline.total : baseline.dimensions[row].score;
        const QString name = total ? tr("参考总分") : (quality.ok() ? quality.dimensions[row].name
            : QStringList{tr("完整性"), tr("准确性"), tr("一致性"), tr("时效性")}[row]);
        m_scoreTable->setItem(row, 0, new QTableWidgetItem(name));
        m_scoreTable->setItem(row, 1, centeredItem(beforeAvailable ? QString::number(first, 'f', 1) : tr("N/A")));
        m_scoreTable->setItem(row, 2, centeredItem(currentAvailable ? QString::number(now, 'f', 1) : tr("N/A")));
        bool comparable = currentAvailable && beforeAvailable && osm::qa::comparableQualityReports(quality, baseline);
        if (total) comparable = comparable && osm::qa::comparableQualityTotals(quality, baseline);
        if ((total || row == 3) && quality.timestampCount > 0)
            comparable = comparable && quality.timestampCount == quality.elementCount && baseline.timestampCount == baseline.elementCount;
        const double delta = now - first;
        m_scoreTable->setItem(row, 3, centeredItem(comparable
            ? (delta > .05 ? QStringLiteral("+") : QString()) + QString::number(delta, 'f', 1) : QStringLiteral("—")));
    }
    QStringList major;
    const auto append = [&](qint64 value, const QString &name) { if (value) major.append(tr("%1 %2").arg(name).arg(value)); };
    append(current.confirmedDangling, tr("确认断链")); append(current.duplicateGroups, tr("重复节点组"));
    append(current.missingRoadNames, tr("道路缺名")); append(current.isolatedNodes, tr("孤立节点"));
    append(current.onewayIssues, tr("单行待核实")); append(current.roadClassSuggestions, tr("等级建议"));
    append(current.unconfirmedDangling, tr("待确认悬挂"));
    m_nextStep->setText(!hasCurrent ? tr("下一步：完成六项检查后查看评分及主要问题；已修改数据需重新检查。")
        : major.isEmpty() ? tr("本轮规则检查未发现问题，可展开评分依据查看覆盖范围。")
        : tr("主要问题：%1。\n建议定位问题、核实后编辑，再运行复检。").arg(major.mid(0, 3).join(tr(" · "))));
    m_issues->setIssues(current);
    m_comparison->setCounts(before, current, hasBefore, hasCurrent);
    updateComparisonTable(before, hasBefore, current, hasCurrent);

    m_run->setText(quality.ok() ? tr("重新检查并评分") : tr("检查并生成评分"));
    m_run->setEnabled(!m_ctrl->busy() && m_ctrl->hasStats());
    m_repair->setEnabled(!m_ctrl->busy() && hasCurrent && current.totalIssues() > 0);
    m_focus->setEnabled(!m_ctrl->busy() && hasCurrent && current.totalIssues() > 0);
    m_export->setEnabled(!m_ctrl->busy() && hasCurrent && quality.ok());
    m_settings->setEnabled(!m_ctrl->busy() && m_ctrl->hasStats());
    m_coverage->setText(quality.ok()
        ? tr("%1 · 可评估权重 %2% · 实地准确性未核验\n时间：近期 %3 / 中间 %4 / 陈旧 %5 / 未来 %6 / 未知 %7")
            .arg(osm::qa::qualityProfileName(quality.profile)).arg(quality.availableWeightPercent(), 0, 'f', 1)
            .arg(quality.ageBuckets[0]).arg(quality.ageBuckets[1]).arg(quality.ageBuckets[2]).arg(quality.ageBuckets[3]).arg(quality.ageBuckets[4])
        : tr("评分参数随工程按图层保存；更改后需重新检查，并建立新基线。"));

    if (quality.ok()) {
        const auto road=quality.externalEvidence.value("roadComparison").toObject();
        const auto extraction=quality.externalEvidence.value("extraction").toObject();
        m_coverage->setText(m_coverage->text()+tr("\n外部道路参照：%1；提取证据：%2（详细见下方评分依据）")
            .arg(road.value("status").toString()==QLatin1String("evaluated")?tr("已评价"):
                (road.isEmpty()?tr("未配置"):tr("区域内无参照，未评估")),
                extraction.isEmpty()?tr("未配置"):tr("已核对")));
    }
    QString explanation;
    if (!quality.ok()) {
        explanation = tr("运行“检查并生成评分”后计算四维分数。编辑或清洗后旧评分失效，复查完成后刷新；N/A 表示无适用数据，不能理解为 0 分或 100 分。");
    } else {
        double weightSum = 0; for (double weight : quality.weights) weightSum += weight;
        explanation = tr("权重：完整性 %1% / 准确性 %2% / 一致性 %3% / 时效性 %4%；无适用维度时按可用权重归一化。\n")
            .arg(100 * quality.weights[0] / weightSum, 0, 'f', 1).arg(100 * quality.weights[1] / weightSum, 0, 'f', 1)
            .arg(100 * quality.weights[2] / weightSum, 0, 'f', 1).arg(100 * quality.weights[3] / weightSum, 0, 'f', 1);
        explanation += quality.evidenceNotes.join(QLatin1Char('\n')) + QLatin1Char('\n');
        explanation += osm::qa::qualityEvidenceSummary(quality.externalEvidence) + QLatin1Char('\n');
        explanation += tr("业务属性方案：%1，适用对象 %2，必需属性组 %3；时效分段为 ≤%4 天、%4–%5 天、>%5 天。权重覆盖不代表统计置信度。\n")
            .arg(osm::qa::qualityProfileName(quality.profile)).arg(quality.profileElementCount)
            .arg(quality.requiredTagGroups.join(QStringLiteral("; "))).arg(quality.recentDays).arg(quality.staleDays);
        explanation += tr("评价时点：%1 UTC（本图层前后对比固定）；OSM 更新时间覆盖 %2/%3，未来时间 %4。时效半衰期 %5 天，缺失时间不参与时效均值，未来时间记 0 分；修改时间不等同于实地核验时间。\n")
            .arg(quality.evaluatedAt.toString(QStringLiteral("yyyy-MM-dd HH:mm:ss")))
            .arg(quality.timestampCount).arg(quality.elementCount).arg(quality.futureTimestampCount)
            .arg(quality.freshnessHalfLifeDays, 0, 'f', 0);
        if (quality.provisional()) explanation += tr("当前为部分数据参考分，不能代表完整四维评价。\n");
        explanation += tr("子指标在维度内等权；以下为全量检查数 / 未通过数 / 分数：\n");
        for (const auto &dimension : quality.dimensions) for (const auto &metric : dimension.metrics)
            explanation += tr("%1：%2 / %3 / %4\n").arg(metric.name).arg(metric.checked).arg(metric.failed)
                .arg(metric.checked ? QString::number(metric.score(), 'f', 1) : tr("N/A"));
        explanation += tr("待确认悬挂、道路等级建议、单行方向待核实线索与孤立节点不直接扣分；问题数量仍保留供人工核查。首次评分基线保留至重新解析文件。");
    }
    m_explanation->setTextFormat(Qt::PlainText);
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
