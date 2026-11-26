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
#include <QFile>
#include <QFileInfo>
#include <QDir>
#include <QInputDialog>
#include <QSaveFile>
#include <QJsonDocument>
#include <QJsonArray>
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
#include <cmath>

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

    auto *referenceRow = new QHBoxLayout;
    m_importReference = new QPushButton(tr("导入外部道路参照…"), m_content);
    m_importReference->setObjectName(QStringLiteral("ImportRoadReference"));
    connect(m_importReference, &QPushButton::clicked, this, &QualityDashboardDock::importRoadReference);
    m_referenceStatus = new QLabel(m_content);
    m_referenceStatus->setTextFormat(Qt::PlainText);
    m_referenceStatus->setWordWrap(true);
    referenceRow->addWidget(m_importReference);
    referenceRow->addWidget(m_referenceStatus, 1);
    contentLayout->insertLayout(1, referenceRow);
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
    contentLayout->insertLayout(2, buttons);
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

void QualityDashboardDock::importRoadReference()
{
    if (m_ctrl->busy() || !m_ctrl->hasStats()) return;
    auto options = m_ctrl->qualityOptions();
    QString path = QFileDialog::getOpenFileName(this, tr("导入外部道路参照"),
        options.evidenceFile, tr("道路参照 (*.geojson *.json);;道路 GeoJSON (*.geojson);;道路参照清单 (*.json)"));
    if (path.isEmpty()) return;

    QFile file(path);
    const bool directImport = QFileInfo(path).suffix().compare(QStringLiteral("geojson"), Qt::CaseInsensitive) == 0;
    const qint64 maxBytes = (directImport ? 32 : 1) * 1024 * 1024;
    if (!file.open(QIODevice::ReadOnly) || file.size() > maxBytes) {
        QMessageBox::warning(this, tr("无法导入道路参照"),
            tr("无法读取文件或文件超过 %1 MiB。较大的道路数据请先分块并使用评分清单。").arg(maxBytes / (1024 * 1024)));
        return;
    }
    auto manifest = QJsonDocument::fromJson(file.read(maxBytes + 1)).object();
    file.close();
    if (directImport) {
        if (manifest.value(QStringLiteral("type")).toString() != QLatin1String("FeatureCollection")
            || !manifest.value(QStringLiteral("features")).isArray() || manifest.contains(QStringLiteral("crs"))) {
            QMessageBox::warning(this, tr("无法导入道路参照"), tr("请选择 WGS84 道路线 GeoJSON FeatureCollection。"));
            return;
        }
        bool accepted = false;
        const auto bounds = QInputDialog::getText(this, tr("指定参照覆盖范围"),
            tr("输入已确认的覆盖范围（西经度,南纬度,东经度,北纬度，使用英文逗号）。\n"
               "按最大 0.5° × 0.5° 划分，可在下一步选全部或单块。"),
            QLineEdit::Normal, {}, &accepted).split(QLatin1Char(','));
        if (!accepted) return;
        double box[4]{};
        bool valid = bounds.size() == 4;
        for (int i = 0; valid && i < 4; ++i) {
            box[i] = bounds[i].trimmed().toDouble(&valid);
            valid = valid && std::isfinite(box[i]);
        }
        if (!valid || box[0] < -180 || box[1] < -75 || box[2] > 180 || box[3] > 75
            || box[0] >= box[2] || box[1] >= box[3]) {
            QMessageBox::warning(this, tr("范围无效"), tr("请按西、南、东、北输入有效经纬度，纬度限于 ±75°。"));
            return;
        }
        const int columns = static_cast<int>(std::ceil((box[2] - box[0]) * 2));
        const int rows = static_cast<int>(std::ceil((box[3] - box[1]) * 2));
        if (columns * rows > 512) {
            QMessageBox::warning(this, tr("范围过大"), tr("单次最多核验 512 块，请缩小范围。"));
            return;
        }
        const auto reference = QFileInfo(path);
        path = QFileDialog::getSaveFileName(this, tr("保存道路参照配置"),
            reference.dir().filePath(reference.completeBaseName() + QStringLiteral("-reference.json")),
            tr("道路参照清单 (*.json)"));
        if (path.isEmpty()) return;
        if (QFileInfo(path).suffix().isEmpty()) path += QStringLiteral(".json");
        if (QFileInfo(path).suffix().compare(QStringLiteral("json"), Qt::CaseInsensitive) != 0
            || QFileInfo(path).canonicalFilePath() == reference.canonicalFilePath()
            || (!QFileInfo(path).canonicalFilePath().isEmpty()
                && QFileInfo(path).canonicalFilePath() == QFileInfo(m_ctrl->filePath()).canonicalFilePath())) {
            QMessageBox::warning(this, tr("无法保存道路参照"), tr("请选择独立的 JSON 配置文件。"));
            return;
        }
        const auto relative = QFileInfo(path).dir().relativeFilePath(reference.absoluteFilePath());
        QJsonArray regions;
        for (int row = 0; row < rows; ++row) {
            const auto lat = [&](int index) { return box[1] + (box[3] - box[1]) * index / rows; };
            for (int column = 0; column < columns; ++column) {
                const auto lon = [&](int index) { return box[0] + (box[2] - box[0]) * index / columns; };
                regions.append(QJsonObject{{"id", tr("第 %1 行第 %2 列").arg(row + 1).arg(column + 1)},
                    {"path", relative}, {"coverage", QJsonArray{lon(column), lat(row), lon(column + 1), lat(row + 1)}}});
            }
        }
        manifest = {{"format", "osm-quality-evidence"}, {"version", 1},
            {"roadReference", QJsonObject{{"source", reference.fileName()}, {"observedAt", QJsonValue::Null},
                {"observationDateStatus", "unknown"}, {"independent", false}, {"crs", "EPSG:4326"},
                {"scoreAccuracy", true}, {"toleranceMeters", 100}, {"regions", regions}}}};
    }
    const auto road = manifest.value(QStringLiteral("roadReference")).toObject();
    if (manifest.value(QStringLiteral("format")).toString() != QLatin1String("osm-quality-evidence")
        || manifest.value(QStringLiteral("version")).toDouble() != 1
        || !road.value(QStringLiteral("scoreAccuracy")).toBool()) {
        QMessageBox::warning(this, tr("无法导入道路参照"),
            tr("请选择启用了 roadReference.scoreAccuracy 的第 1 版评分清单。清单用于指定道路文件、核验范围和容差。"));
        return;
    }

    const auto regions = road.value(QStringLiteral("regions")).toArray();
    const double preparedTolerance = road.value(QStringLiteral("toleranceMeters")).toDouble(20);
    QDialog parameters(this);
    parameters.setWindowTitle(tr("道路参照评分参数"));
    auto *form = new QFormLayout(&parameters);
    auto *scope = new QComboBox(&parameters);
    scope->addItem(tr("全部参照覆盖范围"), QString());
    for (const auto &entry : regions) {
        const auto id = entry.toObject().value(QStringLiteral("id")).toString();
        if (!id.isEmpty()) scope->addItem(id, id);
    }
    auto *tolerance = new QComboBox(&parameters);
    tolerance->addItem(tr("沿用清单（%1 米）").arg(preparedTolerance), 0.0);
    for (const double meters : {2.0, 5.0, 10.0, 20.0, 50.0, 100.0}) {
        if (meters != preparedTolerance && (regions.isEmpty() || meters < preparedTolerance))
            tolerance->addItem(tr("%1 米").arg(meters), meters);
    }
    const QString absolutePath = QFileInfo(path).absoluteFilePath();
    if (options.evidenceFile == absolutePath) {
        scope->setCurrentIndex(std::max(0, scope->findData(options.roadRegion)));
        tolerance->setCurrentIndex(std::max(0, tolerance->findData(options.roadToleranceMeters)));
    }
    form->addRow(tr("核验范围"), scope);
    form->addRow(tr("匹配容差"), tolerance);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &parameters);
    connect(buttons, &QDialogButtonBox::accepted, &parameters, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &parameters, &QDialog::reject);
    form->addRow(buttons);
    if (parameters.exec() != QDialog::Accepted) return;

    if (directImport) {
        QSaveFile output(absolutePath);
        const auto bytes = QJsonDocument(manifest).toJson();
        if (!output.open(QIODevice::WriteOnly) || output.write(bytes) != bytes.size() || !output.commit()) {
            QMessageBox::warning(this, tr("无法保存道路参照"), output.errorString());
            return;
        }
    }
    options.evidenceFile = absolutePath;
    options.roadRegion = scope->currentData().toString();
    options.roadToleranceMeters = tolerance->currentData().toDouble();
    QString error;
    if (!m_ctrl->setQualityOptions(options, &error))
        QMessageBox::warning(this, tr("无法导入道路参照"), error);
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
        const auto path = evidence->text().trimmed().isEmpty() ? QString() : QFileInfo(evidence->text().trimmed()).absoluteFilePath();
        if (path != options.evidenceFile) {
            options.roadRegion.clear();
            options.roadToleranceMeters = 0;
            options.evidenceFile = path;
        }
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
    m_importReference->setEnabled(m_run->isEnabled());
    const auto options = m_ctrl->qualityOptions();
    const QString evidencePath = options.evidenceFile;
    m_referenceStatus->setText(evidencePath.isEmpty()
        ? tr("未配置外部参照，可先导入再检查")
        : tr("已选择清单：%1").arg(QFileInfo(evidencePath).fileName()));
    if (!options.roadRegion.isEmpty()) m_referenceStatus->setText(m_referenceStatus->text() + tr(" · %1").arg(options.roadRegion));
    if (options.roadToleranceMeters > 0)
        m_referenceStatus->setText(m_referenceStatus->text() + tr(" · %1 米").arg(options.roadToleranceMeters));
    m_referenceStatus->setToolTip(evidencePath);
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
        if (quality.referenceAccuracy) {
            explanation += tr("保留的坐标与路径规则诊断（不混入参照准确性分数）：\n");
            for (const auto &metric : quality.intrinsicAccuracy.metrics)
                explanation += tr("%1：%2 / %3 / %4\n").arg(metric.name).arg(metric.checked).arg(metric.failed)
                    .arg(metric.checked?QString::number(metric.score(),'f',1):tr("N/A"));
        }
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
