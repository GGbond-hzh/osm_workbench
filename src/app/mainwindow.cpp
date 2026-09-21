#include "mainwindow.h"
#include "ui_mainwindow.h"

#include "model/osmdata.h"
#include "parseworker.h"
#include "stats/osmstats.h"

#include <QFileDialog>
#include <QFileInfo>
#include <QHeaderView>
#include <QMessageBox>
#include <QTableWidgetItem>
#include <QThread>

MainWindow::MainWindow(QWidget *parent)
    : QMainWindow(parent)
    , ui(new Ui::MainWindow)
{
    ui->setupUi(this);

    connect(ui->browseButton, &QPushButton::clicked, this, &MainWindow::onBrowseClicked);
    connect(ui->parseButton, &QPushButton::clicked, this, &MainWindow::onParseClicked);
    connect(ui->cancelButton, &QPushButton::clicked, this, &MainWindow::onCancelClicked);

    ui->tagTable->setColumnCount(2);
    ui->tagTable->setHorizontalHeaderLabels({tr("标签键"), tr("出现次数")});
    ui->tagTable->horizontalHeader()->setStretchLastSection(true);
    ui->tagTable->setEditTriggers(QAbstractItemView::NoEditTriggers);
}

MainWindow::~MainWindow()
{
    if (m_thread && m_thread->isRunning()) {
        if (m_worker)
            QMetaObject::invokeMethod(m_worker, "cancel", Qt::QueuedConnection);
        m_thread->quit();
        m_thread->wait();
    }
    delete m_worker; // 兜底释放（正常流程中已置 nullptr）
    delete ui;
}

void MainWindow::onBrowseClicked()
{
    const QString path = QFileDialog::getOpenFileName(this, tr("选择 OSM 文件"),
                                                      QString(), tr("OSM 文件 (*.osm *.pbf)")); // [改动] 修改：过滤器支持 .pbf
    if (!path.isEmpty())
        ui->fileEdit->setText(path);
}

void MainWindow::onParseClicked()
{
    const QString path = ui->fileEdit->text();
    if (path.isEmpty() || !QFileInfo::exists(path)) {
        QMessageBox::warning(this, tr("OSM 工作台"), tr("请先选择有效的 OSM 文件"));
        return;
    }

    setUiEnabled(false);
    ui->progressBar->setValue(0);
    ui->progressBar->setVisible(true);

    m_worker = new ParseWorker;
    m_worker->setSourceFile(path);
    m_thread = new QThread(this);
    m_worker->moveToThread(m_thread);
    connect(m_thread, &QThread::started, m_worker, &ParseWorker::run);
    connect(m_worker, &ParseWorker::progressChanged, ui->progressBar, &QProgressBar::setValue);
    connect(m_worker, &ParseWorker::finished, this, &MainWindow::onParseFinished);
    connect(m_worker, &ParseWorker::failed, this, &MainWindow::onParseFailed);
    // worker 在线程退出后由 onParseFinished/onParseFailed/析构函数显式 delete
    m_thread->start();
}

void MainWindow::onCancelClicked()
{
    if (m_worker)
        QMetaObject::invokeMethod(m_worker, "cancel", Qt::QueuedConnection);
}

// [改动] 修改：函数签名新增参数 peakMemoryBytes，接收解析内存占用（字节；-1 表示不可用）
void MainWindow::onParseFinished(std::shared_ptr<osm::OsmData> data, double elapsedMs, qint64 peakMemoryBytes)
{
    m_thread->quit();
    m_thread->wait();
    delete m_worker;
    m_worker = nullptr;
    m_thread->deleteLater();
    m_thread = nullptr;

    m_data = std::move(data);
    setUiEnabled(true);
    ui->progressBar->setVisible(false);

    const osm::OsmStats stats = osm::computeStats(*m_data);
    // [改动] 修改：概览文本由 4 项改为 5 项，新增“解析内存占用”一行
    QString statsText = tr("节点数: %1\n路径数: %2\n关系数: %3\n解析耗时: %4 ms")
                            .arg(stats.nodeCount)
                            .arg(stats.wayCount)
                            .arg(stats.relationCount)
                            .arg(elapsedMs, 0, 'f', 0);
    if (peakMemoryBytes >= 0)
        statsText += tr("\n解析内存占用: %1 MB").arg(peakMemoryBytes / 1048576.0, 0, 'f', 2);
    else
        statsText += tr("\n解析内存占用: 不可用");
    ui->statsLabel->setText(statsText);

    const int top = qMin(20, stats.tagKeyCounts.size());
    ui->tagTable->setRowCount(top);
    for (int i = 0; i < top; ++i) {
        ui->tagTable->setItem(i, 0, new QTableWidgetItem(stats.tagKeyCounts[i].key));
        ui->tagTable->setItem(i, 1, new QTableWidgetItem(QString::number(stats.tagKeyCounts[i].count)));
    }
    statusBar()->showMessage(tr("解析完成"), 5000);
}

void MainWindow::onParseFailed(const QString &message)
{
    m_thread->quit();
    m_thread->wait();
    delete m_worker;
    m_worker = nullptr;
    m_thread->deleteLater();
    m_thread = nullptr;

    setUiEnabled(true);
    ui->progressBar->setVisible(false);
    QMessageBox::critical(this, tr("解析失败"), message);
}

void MainWindow::setUiEnabled(bool enabled)
{
    ui->browseButton->setEnabled(enabled);
    ui->parseButton->setEnabled(enabled);
    ui->fileEdit->setEnabled(enabled);
    ui->cancelButton->setEnabled(!enabled);
}
