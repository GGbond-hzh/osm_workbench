// ============================================================================
// appcontroller.cpp —— 控制器实现：线程调度、状态拼装与线程回收
// 所属：src/app（osm_workbench 可执行目标）
//
// 作用：parse()/exportTo() 创建 worker + QThread 并接线信号；onParseFinished
//       把统计拼装成概览文本与标签 Top20 模型；onParseFailed/onExportFailed
//       转成界面提示；finishThread()/finishExportThread() 回收线程。
// 思路：worker 一律经 finished/failed → deleteLater() 在所属线程销毁，
//       QThread 用 quit()+wait() 回收，避免跨线程销毁 QObject；
//       cancel() 直接置 worker 的原子标志（工作线程运行期事件循环未启动，
//       不能依赖跨线程队列信号）。
// 调用：QML 经 ctrl 属性调用；信号驱动 Main.qml 的界面更新。
// ============================================================================

#include "appcontroller.h"

#include "exportworker.h"
#include "model/osmdata.h"
#include "parseworker.h"
#include "stats/osmstats.h"
#include "tagcountmodel.h"

#include <QFileInfo>
#include <QThread>

AppController::AppController(QObject *parent)
    : QObject(parent)
    , m_statsText(tr("尚未解析数据"))
    , m_tagModel(new TagCountModel(this))
{
}

AppController::~AppController()
{
    finishThread();
    finishExportThread();
}

void AppController::setFilePath(const QString &path)
{
    if (m_filePath == path)
        return;
    m_filePath = path;
    // 供 QML 大文件导出确认使用
    m_fileSizeBytes = QFileInfo(path).size();
    emit filePathChanged();
}

void AppController::setFileUrl(const QUrl &url)
{
    const QString localPath = url.isLocalFile() ? url.toLocalFile() : url.toString();
    setFilePath(localPath);
}

QAbstractListModel *AppController::tagModel() const
{
    return m_tagModel;
}

void AppController::parse()
{
    if (m_busy)
        return;
    if (m_filePath.isEmpty() || !QFileInfo::exists(m_filePath)) {
        emit parseFailed(tr("请先选择有效的 OSM 文件"));
        return;
    }

    m_busy = true;
    emit busyChanged();
    m_progress = 0;
    emit progressChanged();

    m_worker = new ParseWorker;
    m_worker->setSourceFile(m_filePath);
    m_thread = new QThread(this);
    m_worker->moveToThread(m_thread);
    connect(m_thread, &QThread::started, m_worker, &ParseWorker::run);
    connect(m_worker, &ParseWorker::progressChanged, this, &AppController::onProgress);
    connect(m_worker, &ParseWorker::finished, this, &AppController::onParseFinished);
    connect(m_worker, &ParseWorker::failed, this, &AppController::onParseFailed);
    // 工作对象必须在其所属线程中销毁。原来的 finishThread() 从 GUI 线程
    // delete m_worker，会导致跨线程 QObject 销毁，下一次解析可能失效。
    connect(m_worker, &ParseWorker::finished, m_worker, &QObject::deleteLater);
    connect(m_worker, &ParseWorker::failed, m_worker, &QObject::deleteLater);
    connect(m_worker, &ParseWorker::finished, m_thread, &QThread::quit);
    connect(m_worker, &ParseWorker::failed, m_thread, &QThread::quit);
    m_thread->start();
}

void AppController::cancel()
{
    // run() 执行期间工作线程的事件循环尚未运行，QueuedConnection 永远
    // 无法及时执行。cancel() 只写原子标志，跨线程直接调用是安全的。
    if (m_worker)
        m_worker->cancel();
    if (m_exportWorker)
        m_exportWorker->cancel();
}

void AppController::exportTo(const QUrl &saveUrl)
{
    if (m_busy)
        return;
    const QString outputPath = saveUrl.isLocalFile() ? saveUrl.toLocalFile() : saveUrl.toString();
    if (outputPath.isEmpty()) {
        emit exportFailed(tr("未选择导出文件"));
        return;
    }

    m_busy = true;
    emit busyChanged();
    m_progress = 0;
    emit progressChanged();

    m_exportWorker = new ExportWorker;
    m_exportWorker->setSourceFile(m_filePath);
    m_exportWorker->setOutputFile(outputPath);
    m_exportThread = new QThread(this);
    m_exportWorker->moveToThread(m_exportThread);
    connect(m_exportThread, &QThread::started, m_exportWorker, &ExportWorker::run);
    connect(m_exportWorker, &ExportWorker::progressChanged, this, &AppController::onExportProgress);
    connect(m_exportWorker, &ExportWorker::exportFinished, this, &AppController::onExportFinished);
    connect(m_exportWorker, &ExportWorker::exportFailed, this, &AppController::onExportFailed);
    // 生命周期与 parse() 中 ParseWorker 相同：worker 在其所属线程释放
    connect(m_exportWorker, &ExportWorker::exportFinished, m_exportWorker, &QObject::deleteLater);
    connect(m_exportWorker, &ExportWorker::exportFailed, m_exportWorker, &QObject::deleteLater);
    connect(m_exportWorker, &ExportWorker::exportFinished, m_exportThread, &QThread::quit);
    connect(m_exportWorker, &ExportWorker::exportFailed, m_exportThread, &QThread::quit);
    m_exportThread->start();
}

void AppController::onExportProgress(int percent)
{
    m_progress = percent;
    emit progressChanged();
}

void AppController::onExportFinished(const QString &path, double elapsedMs)
{
    finishExportThread();
    m_busy = false;
    emit busyChanged();
    m_progress = 100;
    emit progressChanged();
    emit exportFinished(path, elapsedMs);
}

void AppController::onExportFailed(const QString &message)
{
    finishExportThread();
    m_busy = false;
    emit busyChanged();
    emit exportFailed(message);
}

void AppController::finishExportThread()
{
    if (m_exportThread && m_exportThread->isRunning()) {
        m_exportThread->quit();
        m_exportThread->wait();
    }
    // worker 已通过 finished/failed -> deleteLater() 在工作线程中释放
    m_exportWorker = nullptr;
    if (m_exportThread) {
        m_exportThread->deleteLater();
        m_exportThread = nullptr;
    }
}

void AppController::clearStatistics()
{
    if (m_busy)
        return;

    m_data.reset();
    m_tagModel->setRows({});
    m_statsText = tr("尚未解析数据");
    m_progress = 0;
    emit progressChanged();
    emit statsChanged();
}

void AppController::onProgress(int percent)
{
    m_progress = percent;
    emit progressChanged();
}

void AppController::onParseFinished(std::shared_ptr<osm::OsmData> data, double elapsedMs, qint64 peakMemoryBytes)
{
    finishThread();

    m_data = std::move(data);
    m_busy = false;
    emit busyChanged();
    m_progress = 100;
    emit progressChanged();

    const osm::OsmStats stats = osm::computeStats(*m_data);
    // 概览文本与原 UI 保持一致（5 项，含解析内存占用）
    QString statsText = tr("节点数: %1\n路径数: %2\n关系数: %3\n解析耗时: %4 ms")
                            .arg(stats.nodeCount)
                            .arg(stats.wayCount)
                            .arg(stats.relationCount)
                            .arg(elapsedMs, 0, 'f', 0);
    if (peakMemoryBytes >= 0)
        statsText += tr("\n解析内存占用: %1 MB").arg(peakMemoryBytes / 1048576.0, 0, 'f', 2);
    else
        statsText += tr("\n解析内存占用: 不可用");
    m_statsText = statsText;
    emit statsChanged();

    // 标签 Top 20（与原 UI 一致：count 降序，最多 20 行）
    const int top = qMin(20, stats.tagKeyCounts.size());
    QList<QPair<QString, qint64>> rows;
    rows.reserve(top);
    for (int i = 0; i < top; ++i)
        rows.append({ stats.tagKeyCounts[i].key, stats.tagKeyCounts[i].count });
    m_tagModel->setRows(rows);

    emit parseFinished();
}

void AppController::onParseFailed(const QString &message)
{
    finishThread();

    m_busy = false;
    emit busyChanged();
    emit parseFailed(message);
}

void AppController::finishThread()
{
    if (m_thread && m_thread->isRunning()) {
        m_thread->quit();
        m_thread->wait();
    }
    // worker 已通过 finished/failed -> deleteLater() 在工作线程中释放。
    m_worker = nullptr;
    if (m_thread) {
        m_thread->deleteLater();
        m_thread = nullptr;
    }
}

