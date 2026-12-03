// ============================================================================
// batchprocessdialog.cpp —— 多图层批处理窗口实现
// 所属：src/app/ui/dialogs
// ============================================================================

#include "batchprocessdialog.h"

#include "data/geometry/CrsCatalog.h"

#include <QCheckBox>
#include <QCloseEvent>
#include <QComboBox>
#include <QDateTime>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QGridLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QProgressBar>
#include <QPushButton>
#include <QSignalBlocker>
#include <QStandardPaths>
#include <QTableWidget>
#include <QThread>
#include <QTreeWidget>
#include <QVBoxLayout>

namespace app {

namespace {

QString defaultDocumentsPath()
{
    QString path = QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation);
    if (path.isEmpty())
        path = QDir::homePath();
    return path;
}

QString defaultReportPath()
{
    return QDir(defaultDocumentsPath()).filePath(
        QStringLiteral("osm_batch_%1.csv")
            .arg(QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd_HHmmss"))));
}

QString statusText(const BatchLayerResult &result)
{
    if (result.cancelled)
        return BatchProcessDialog::tr("已取消");
    return result.ok ? BatchProcessDialog::tr("成功") : BatchProcessDialog::tr("失败");
}

} // namespace

BatchProcessDialog::BatchProcessDialog(const QVector<BatchLayerInput> &layers, QWidget *parent)
    : QDialog(parent)
    , m_layers(layers)
{
    setObjectName(QStringLiteral("BatchProcessDialog"));
    setWindowTitle(tr("批量处理"));
    setMinimumSize(820, 680);
    resize(920, 760);
    buildUi();
    updateSelectionSummary();

    m_topology->setChecked(true);
    m_attributes->setChecked(true);
    m_quality->setChecked(true);
    updateState();
}

BatchProcessDialog::~BatchProcessDialog()
{
    if (m_worker)
        m_worker->cancel();
    finishThread();
}

void BatchProcessDialog::buildUi()
{
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(14, 14, 14, 14);
    layout->setSpacing(10);

    auto *layersGroup = new QGroupBox(tr("输入图层"), this);
    auto *layersLayout = new QVBoxLayout(layersGroup);
    auto *selectionBar = new QHBoxLayout;
    auto *selectAll = new QPushButton(tr("全选"), layersGroup);
    auto *selectNone = new QPushButton(tr("全不选"), layersGroup);
    selectAll->setObjectName(QStringLiteral("BatchSelectAll"));
    selectNone->setObjectName(QStringLiteral("BatchSelectNone"));
    m_selectionSummary = new QLabel(layersGroup);
    m_selectionSummary->setObjectName(QStringLiteral("BatchSelectionSummary"));
    selectionBar->addWidget(selectAll);
    selectionBar->addWidget(selectNone);
    selectionBar->addStretch();
    selectionBar->addWidget(m_selectionSummary);
    layersLayout->addLayout(selectionBar);

    m_layerTree = new QTreeWidget(layersGroup);
    m_layerTree->setObjectName(QStringLiteral("BatchLayerTree"));
    m_layerTree->setColumnCount(3);
    m_layerTree->setHeaderLabels({tr("图层"), tr("数据源"), tr("当前状态")});
    m_layerTree->setUniformRowHeights(true);
    m_layerTree->setRootIsDecorated(false);
    m_layerTree->setAlternatingRowColors(true);
    m_layerTree->header()->setSectionResizeMode(0, QHeaderView::ResizeToContents);
    m_layerTree->header()->setSectionResizeMode(1, QHeaderView::Stretch);
    m_layerTree->header()->setSectionResizeMode(2, QHeaderView::ResizeToContents);
    for (int i = 0; i < m_layers.size(); ++i) {
        const auto &layer = m_layers.at(i);
        auto *item = new QTreeWidgetItem(m_layerTree);
        item->setData(0, Qt::UserRole, i);
        item->setText(0, layer.displayName);
        item->setText(1, QDir::toNativeSeparators(layer.sourcePath));
        item->setToolTip(1, QDir::toNativeSeparators(layer.sourcePath));
        item->setText(2, layer.snapshot ? tr("工作区结果") : tr("源文件"));
        item->setCheckState(0, Qt::Checked);
    }
    for (int i = 0; i < m_layerTree->columnCount(); ++i)
        m_layerTree->resizeColumnToContents(i);
    layersLayout->addWidget(m_layerTree, 1);
    layout->addWidget(layersGroup, 1);

    auto *optionsGroup = new QGroupBox(tr("处理流程"), this);
    auto *optionsLayout = new QGridLayout(optionsGroup);
    m_topology = new QCheckBox(tr("拓扑检查"), optionsGroup);
    m_attributes = new QCheckBox(tr("道路属性检查"), optionsGroup);
    m_quality = new QCheckBox(tr("四维质量评分"), optionsGroup);
    m_clean = new QCheckBox(tr("自动清洗"), optionsGroup);
    m_topology->setObjectName(QStringLiteral("BatchTopology"));
    m_attributes->setObjectName(QStringLiteral("BatchAttributes"));
    m_quality->setObjectName(QStringLiteral("BatchQuality"));
    m_clean->setObjectName(QStringLiteral("BatchClean"));
    m_clean->setToolTip(tr("执行拓扑清洗与道路属性清洗；质量评分基于清洗后的数据。"));
    m_snapUnconfirmed = new QCheckBox(tr("吸附待确认悬挂端点"), optionsGroup);
    m_snapUnconfirmed->setToolTip(tr("默认关闭。仅在确认这些端点属于断链时启用。"));
    optionsLayout->addWidget(m_topology, 0, 0);
    optionsLayout->addWidget(m_attributes, 0, 1);
    optionsLayout->addWidget(m_quality, 0, 2);
    optionsLayout->addWidget(m_clean, 0, 3);
    optionsLayout->addWidget(m_snapUnconfirmed, 1, 0, 1, 2);
    auto *crsLabel = new QLabel(tr("坐标转换："), optionsGroup);
    m_targetCrs = new QComboBox(optionsGroup);
    m_targetCrs->setObjectName(QStringLiteral("BatchTargetCrs"));
    m_targetCrs->addItem(tr("不转换"), QString());
    for (const auto &crs : core::crsCatalog())
        m_targetCrs->addItem(QStringLiteral("%1（%2）").arg(crs.name, crs.authId), crs.authId);
    optionsLayout->addWidget(crsLabel, 2, 0);
    optionsLayout->addWidget(m_targetCrs, 2, 1, 1, 3);
    layout->addWidget(optionsGroup);

    auto *outputGroup = new QGroupBox(tr("输出"), this);
    auto *outputForm = new QFormLayout(outputGroup);
    auto *reportRow = new QHBoxLayout;
    m_reportPath = new QLineEdit(defaultReportPath(), outputGroup);
    m_reportPath->setObjectName(QStringLiteral("BatchReportPath"));
    auto *browseReport = new QPushButton(tr("浏览…"), outputGroup);
    browseReport->setObjectName(QStringLiteral("BatchBrowseReport"));
    reportRow->addWidget(m_reportPath, 1);
    reportRow->addWidget(browseReport);
    outputForm->addRow(tr("批次报告："), reportRow);

    auto *writeRow = new QHBoxLayout;
    m_writeProcessed = new QCheckBox(tr("另存处理后图层"), outputGroup);
    m_writeProcessed->setObjectName(QStringLiteral("BatchWriteProcessed"));
    m_outputFormat = new QComboBox(outputGroup);
    m_outputFormat->setObjectName(QStringLiteral("BatchOutputFormat"));
    m_outputFormat->addItem(tr("OSMX 中间格式"), QStringLiteral("osmx"));
    m_outputFormat->addItem(tr("JSON"), QStringLiteral("json"));
    writeRow->addWidget(m_writeProcessed);
    writeRow->addWidget(m_outputFormat);
    writeRow->addStretch();
    outputForm->addRow(QString(), writeRow);

    auto *directoryRow = new QHBoxLayout;
    const QString initialOutput = QDir(QFileInfo(defaultReportPath()).absolutePath())
                                      .filePath(QStringLiteral("batch_outputs"));
    m_outputDirectory = new QLineEdit(initialOutput, outputGroup);
    m_outputDirectory->setObjectName(QStringLiteral("BatchOutputDirectory"));
    auto *browseOutput = new QPushButton(tr("浏览…"), outputGroup);
    browseOutput->setObjectName(QStringLiteral("BatchBrowseOutput"));
    directoryRow->addWidget(m_outputDirectory, 1);
    directoryRow->addWidget(browseOutput);
    outputForm->addRow(tr("产物目录："), directoryRow);
    layout->addWidget(outputGroup);

    m_stage = new QLabel(tr("就绪"), this);
    m_stage->setObjectName(QStringLiteral("BatchStageLabel"));
    m_stage->setWordWrap(true);
    m_progress = new QProgressBar(this);
    m_progress->setObjectName(QStringLiteral("BatchProgress"));
    m_progress->setRange(0, 100);
    m_progress->setValue(0);
    layout->addWidget(m_stage);
    layout->addWidget(m_progress);

    m_results = new QTableWidget(this);
    m_results->setObjectName(QStringLiteral("BatchResults"));
    m_results->setColumnCount(7);
    m_results->setHorizontalHeaderLabels(
        {tr("图层"), tr("状态"), tr("要素"), tr("质量问题"), tr("质量分"), tr("耗时"), tr("输出")});
    m_results->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_results->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_results->setAlternatingRowColors(true);
    m_results->verticalHeader()->setVisible(false);
    m_results->horizontalHeader()->setSectionResizeMode(0, QHeaderView::ResizeToContents);
    m_results->horizontalHeader()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
    m_results->horizontalHeader()->setSectionResizeMode(2, QHeaderView::ResizeToContents);
    m_results->horizontalHeader()->setSectionResizeMode(3, QHeaderView::ResizeToContents);
    m_results->horizontalHeader()->setSectionResizeMode(4, QHeaderView::ResizeToContents);
    m_results->horizontalHeader()->setSectionResizeMode(5, QHeaderView::ResizeToContents);
    m_results->horizontalHeader()->setSectionResizeMode(6, QHeaderView::Stretch);
    layout->addWidget(m_results, 1);

    auto *buttons = new QHBoxLayout;
    m_close = new QPushButton(tr("关闭"), this);
    m_start = new QPushButton(tr("开始处理"), this);
    m_start->setObjectName(QStringLiteral("BatchStart"));
    m_start->setDefault(true);
    buttons->addStretch();
    buttons->addWidget(m_close);
    buttons->addWidget(m_start);
    layout->addLayout(buttons);

    connect(selectAll, &QPushButton::clicked, this, [this] {
        const QSignalBlocker blocker(m_layerTree);
        for (int i = 0; i < m_layerTree->topLevelItemCount(); ++i)
            m_layerTree->topLevelItem(i)->setCheckState(0, Qt::Checked);
        updateSelectionSummary();
        updateState();
    });
    connect(selectNone, &QPushButton::clicked, this, [this] {
        const QSignalBlocker blocker(m_layerTree);
        for (int i = 0; i < m_layerTree->topLevelItemCount(); ++i)
            m_layerTree->topLevelItem(i)->setCheckState(0, Qt::Unchecked);
        updateSelectionSummary();
        updateState();
    });
    connect(m_layerTree, &QTreeWidget::itemChanged, this, [this] {
        updateSelectionSummary();
        updateState();
    });
    for (QCheckBox *box : {m_topology, m_attributes, m_quality, m_clean, m_writeProcessed})
        connect(box, &QCheckBox::toggled, this, &BatchProcessDialog::updateState);
    connect(m_targetCrs, &QComboBox::currentIndexChanged, this, &BatchProcessDialog::updateState);
    connect(m_reportPath, &QLineEdit::textChanged, this, &BatchProcessDialog::updateState);
    connect(m_outputDirectory, &QLineEdit::textChanged, this, &BatchProcessDialog::updateState);
    connect(browseReport, &QPushButton::clicked, this, &BatchProcessDialog::chooseReportPath);
    connect(browseOutput, &QPushButton::clicked, this, &BatchProcessDialog::chooseOutputDirectory);
    connect(m_start, &QPushButton::clicked, this, &BatchProcessDialog::startProcessing);
    connect(m_close, &QPushButton::clicked, this, &BatchProcessDialog::cancelOrClose);
}

void BatchProcessDialog::updateSelectionSummary()
{
    const int selected = selectedLayers().size();
    m_selectionSummary->setText(tr("已选择 %1 / %2 个图层").arg(selected).arg(m_layers.size()));
}

void BatchProcessDialog::updateState()
{
    if (!m_start)
        return;
    const bool hasLayers = !selectedLayers().isEmpty();
    const bool hasAction = m_topology->isChecked() || m_attributes->isChecked()
                           || m_quality->isChecked() || m_clean->isChecked()
                           || !m_targetCrs->currentData().toString().isEmpty()
                           || m_writeProcessed->isChecked();
    const bool hasReport = !m_reportPath->text().trimmed().isEmpty();
    const bool hasOutput = !m_writeProcessed->isChecked()
                           || !m_outputDirectory->text().trimmed().isEmpty();
    m_start->setEnabled(!m_running && hasLayers && hasAction && hasReport && hasOutput);
    m_snapUnconfirmed->setEnabled(!m_running && m_clean->isChecked());
    m_outputFormat->setEnabled(!m_running && m_writeProcessed->isChecked());
    m_outputDirectory->setEnabled(!m_running && m_writeProcessed->isChecked());
    if (auto *button = findChild<QPushButton *>(QStringLiteral("BatchBrowseReport")))
        button->setEnabled(!m_running);
    if (auto *button = findChild<QPushButton *>(QStringLiteral("BatchBrowseOutput")))
        button->setEnabled(!m_running && m_writeProcessed->isChecked());
    for (const QString &name : {QStringLiteral("BatchSelectAll"), QStringLiteral("BatchSelectNone")})
        if (auto *button = findChild<QPushButton *>(name))
            button->setEnabled(!m_running);
}

QVector<BatchLayerInput> BatchProcessDialog::selectedLayers() const
{
    QVector<BatchLayerInput> selected;
    if (!m_layerTree)
        return selected;
    for (int i = 0; i < m_layerTree->topLevelItemCount(); ++i) {
        const QTreeWidgetItem *item = m_layerTree->topLevelItem(i);
        if (item->checkState(0) != Qt::Checked)
            continue;
        const int index = item->data(0, Qt::UserRole).toInt();
        if (index >= 0 && index < m_layers.size())
            selected.append(m_layers.at(index));
    }
    return selected;
}

BatchProcessOptions BatchProcessDialog::currentOptions() const
{
    BatchProcessOptions options;
    options.topology = m_topology->isChecked();
    options.attributes = m_attributes->isChecked();
    options.quality = m_quality->isChecked();
    options.clean = m_clean->isChecked();
    options.snapUnconfirmed = m_snapUnconfirmed->isEnabled()
                              && m_snapUnconfirmed->isChecked();
    options.targetCrs = m_targetCrs->currentData().toString();
    options.writeProcessed = m_writeProcessed->isChecked();
    options.outputFormat = m_outputFormat->currentData().toString();
    options.outputDirectory = m_outputDirectory->text().trimmed();
    options.reportPath = m_reportPath->text().trimmed();
    return options;
}

void BatchProcessDialog::chooseReportPath()
{
    if (m_running)
        return;
    QString path = QFileDialog::getSaveFileName(
        this, tr("保存批次报告"), m_reportPath->text(), tr("CSV 表格 (*.csv)"));
    if (path.isEmpty())
        return;
    if (QFileInfo(path).suffix().isEmpty())
        path += QStringLiteral(".csv");
    m_reportPath->setText(path);
    if (m_outputDirectory->text().trimmed().isEmpty()) {
        m_outputDirectory->setText(
            QDir(QFileInfo(path).absolutePath()).filePath(QStringLiteral("batch_outputs")));
    }
}

void BatchProcessDialog::chooseOutputDirectory()
{
    if (m_running)
        return;
    const QString path = QFileDialog::getExistingDirectory(
        this, tr("选择处理后图层的输出目录"), m_outputDirectory->text());
    if (!path.isEmpty())
        m_outputDirectory->setText(path);
}

void BatchProcessDialog::startProcessing()
{
    if (m_running)
        return;
    const auto layers = selectedLayers();
    auto options = currentOptions();
    if (layers.isEmpty()) {
        QMessageBox::information(this, tr("批量处理"), tr("请至少选择一个图层。"));
        return;
    }
    if (options.reportPath.isEmpty()) {
        QMessageBox::information(this, tr("批量处理"), tr("请指定批次报告文件。"));
        return;
    }
    if (QFileInfo(options.reportPath).suffix().isEmpty()) {
        options.reportPath += QStringLiteral(".csv");
        m_reportPath->setText(options.reportPath);
    }
    if (options.writeProcessed) {
        if (options.outputDirectory.isEmpty()) {
            QMessageBox::information(this, tr("批量处理"), tr("请指定处理后图层的输出目录。"));
            return;
        }
        QDir output(options.outputDirectory);
        if (!output.exists() && !QDir().mkpath(output.absolutePath())) {
            QMessageBox::warning(this, tr("批量处理"),
                                 tr("无法创建输出目录：\n%1").arg(output.absolutePath()));
            return;
        }
    }

    m_resultRows.clear();
    m_results->clearContents();
    m_results->setRowCount(layers.size());
    for (int row = 0; row < layers.size(); ++row) {
        const auto &layer = layers.at(row);
        m_resultRows.insert(layer.layerId, row);
        m_results->setItem(row, 0, new QTableWidgetItem(layer.displayName));
        m_results->setItem(row, 1, new QTableWidgetItem(tr("等待")));
        for (int column = 2; column < m_results->columnCount(); ++column)
            m_results->setItem(row, column, new QTableWidgetItem);
    }
    m_progress->setValue(0);
    m_stage->setText(tr("准备批处理…"));
    setRunning(true);

    m_worker = new BatchProcessWorker;
    m_worker->setLayers(layers);
    m_worker->setOptions(options);
    m_thread = new QThread(this);
    m_worker->moveToThread(m_thread);

    connect(m_thread, &QThread::started, m_worker, &BatchProcessWorker::run);
    connect(m_worker, &BatchProcessWorker::progressChanged, this,
            [this](int value) { m_progress->setValue(value); });
    connect(m_worker, &BatchProcessWorker::stageChanged, this,
            [this](const QString &stage) { m_stage->setText(stage); });
    connect(m_worker, &BatchProcessWorker::layerStarted, this,
            [this](int index, const QString &) {
                const int row = index;
                if (row >= 0 && m_results->item(row, 1))
                    m_results->item(row, 1)->setText(tr("处理中"));
            });
    connect(m_worker, &BatchProcessWorker::layerFinished, this,
            &BatchProcessDialog::onLayerFinished);
    connect(m_worker, &BatchProcessWorker::finished, this,
            &BatchProcessDialog::onFinished);
    connect(m_worker, &BatchProcessWorker::failed, this,
            &BatchProcessDialog::onFailed);
    m_thread->start();
}

void BatchProcessDialog::onLayerFinished(const BatchLayerResult &result)
{
    const int row = m_resultRows.value(result.layerId, -1);
    if (row < 0)
        return;
    auto set = [this, row](int column, const QString &text, const QString &tip = {}) {
        auto *item = m_results->item(row, column);
        if (!item)
            item = new QTableWidgetItem;
        item->setText(text);
        if (!tip.isEmpty())
            item->setToolTip(tip);
        m_results->setItem(row, column, item);
    };
    set(1, statusText(result), result.error);
    set(2, tr("%1 / %2 / %3").arg(result.nodes).arg(result.ways).arg(result.relations));
    set(3, tr("拓扑 %1 · 属性 %2")
               .arg(result.danglingEdges + result.isolatedNodes + result.duplicateGroups)
               .arg(result.attributeIssues));
    set(4, result.qualityAvailable ? QString::number(result.qualityTotal, 'f', 2)
                                   : QStringLiteral("N/A"));
    set(5, tr("%1 ms").arg(result.elapsedMs, 0, 'f', 0));
    set(6, QDir::toNativeSeparators(result.outputPath), result.error);
}

void BatchProcessDialog::onFinished(const std::shared_ptr<BatchProcessResult> &result)
{
    finishThread();
    setRunning(false);
    if (!result)
        return;
    m_progress->setValue(result->cancelled ? 0 : 100);
    QString summary = tr("完成：成功 %1 个，失败 %2 个，总耗时 %3 s")
                          .arg(result->succeeded)
                          .arg(result->failed)
                          .arg(result->elapsedMs / 1000.0, 0, 'f', 1);
    if (result->cancelled)
        summary = tr("批次已取消。已完成的 %1 个图层结果仍保存在报告中。")
                      .arg(result->layers.size());
    if (!result->error.isEmpty())
        summary += tr("；%1").arg(result->error);
    m_stage->setText(summary);
    if (!result->error.isEmpty()) {
        QMessageBox::warning(this, tr("批量处理"), result->error);
    }
}

void BatchProcessDialog::onFailed(const QString &message)
{
    finishThread();
    setRunning(false);
    m_progress->setValue(0);
    m_stage->setText(message);
    QMessageBox::warning(this, tr("批量处理"), message);
}

void BatchProcessDialog::setRunning(bool running)
{
    m_running = running;
    m_layerTree->setEnabled(!running);
    for (QWidget *widget : {static_cast<QWidget *>(m_topology),
                            static_cast<QWidget *>(m_attributes),
                            static_cast<QWidget *>(m_quality),
                            static_cast<QWidget *>(m_clean),
                            static_cast<QWidget *>(m_snapUnconfirmed),
                            static_cast<QWidget *>(m_targetCrs),
                            static_cast<QWidget *>(m_writeProcessed),
                            static_cast<QWidget *>(m_outputFormat),
                            static_cast<QWidget *>(m_reportPath),
                            static_cast<QWidget *>(m_outputDirectory)})
        widget->setEnabled(!running);
    for (const QString &name : {QStringLiteral("BatchSelectAll"), QStringLiteral("BatchSelectNone"),
                             QStringLiteral("BatchBrowseReport"), QStringLiteral("BatchBrowseOutput")}) {
        if (auto *button = findChild<QPushButton *>(name))
            button->setEnabled(!running);
    }
    m_close->setText(running ? tr("停止任务") : tr("关闭"));
    m_close->setEnabled(true);
    m_start->setText(running ? tr("处理中…") : tr("开始处理"));
    updateState();
}

void BatchProcessDialog::finishThread()
{
    if (m_thread && m_thread->isRunning()) {
        m_thread->quit();
        m_thread->wait();
    }
    delete m_worker;
    m_worker = nullptr;
    if (m_thread) {
        m_thread->deleteLater();
        m_thread = nullptr;
    }
}

void BatchProcessDialog::cancelOrClose()
{
    if (!m_running) {
        QDialog::reject();
        return;
    }
    if (m_worker)
        m_worker->cancel();
    m_stage->setText(tr("正在停止，当前图层完成后退出…"));
    m_close->setEnabled(false);
}

void BatchProcessDialog::closeEvent(QCloseEvent *event)
{
    if (m_running) {
        event->ignore();
        cancelOrClose();
        return;
    }
    QDialog::closeEvent(event);
}

void BatchProcessDialog::reject()
{
    if (m_running) {
        cancelOrClose();
        return;
    }
    QDialog::reject();
}

} // namespace app
