// ============================================================================
// 后台解析与显示几何构建
// 支持 OSM XML、PBF 和 OSMX；保留取消语义并测量解析峰值内存。
// ============================================================================

#include "parseworker.h"
#include "io/format/osmbinaryreader.h"
#include "io/datacache.h"
#include "data/osm/osmdata.h"
#include "io/parser/osmparser.h"

#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QDateTime>
#include <exception>

// ============ [改动] 新增：解析内存占用测量（Windows 用 psapi，其他平台返回 -1） ============
#ifdef Q_OS_WIN
#include <windows.h> // 必须先于 psapi.h（后者依赖 WINAPI/BOOL 定义）
#include <psapi.h>
#endif

// [改动] 新增：读取当前进程工作集大小（字节），失败返回 -1
static qint64 currentWorkingSetBytes()
{
#ifdef Q_OS_WIN
    PROCESS_MEMORY_COUNTERS pmc{};
    if (GetProcessMemoryInfo(GetCurrentProcess(), &pmc, sizeof(pmc)))
        return static_cast<qint64>(pmc.WorkingSetSize);
#endif
    return -1;
}

// [改动] 新增：读取当前进程历史峰值工作集大小（字节），失败返回 -1
static qint64 peakWorkingSetBytes()
{
#ifdef Q_OS_WIN
    PROCESS_MEMORY_COUNTERS pmc{};
    if (GetProcessMemoryInfo(GetCurrentProcess(), &pmc, sizeof(pmc)))
        return static_cast<qint64>(pmc.PeakWorkingSetSize);
#endif
    return -1;
}
// ============ [改动] 结束 ============

ParseWorker::ParseWorker(QObject *parent)
    : QObject(parent)
{
}

void ParseWorker::setSourceFile(const QString &path)
{
    m_path = path;
}

void ParseWorker::run()
{
    try {
    osm::io::discardParsedData();
    const QFileInfo before(m_path);
    const auto sourceSize = before.size();
    const auto sourceModified = before.lastModified();
    emit phaseChanged(tr("读取源文件"));
    QFile file(m_path);
    if (!file.open(QIODevice::ReadOnly)) {
        emit failed(tr("无法打开文件: %1").arg(file.errorString()));
        return;
    }
    // [改动] 新增：.osmx 是本项目的中间格式，直接走二进制读取器（与导出侧一致）
    const QString suffix = QFileInfo(m_path).suffix().toLower();
    const bool isOsmx = (suffix == QLatin1String("osmx"));
    std::unique_ptr<osm::OsmParser> parser;
    if (!isOsmx) {
        parser = osm::OsmParser::createForPath(m_path);
        if (!parser) {
            // [改动] 修改：提示文案支持 .osmx 中间格式
            emit failed(tr("不支持的文件格式（支持 .osm、.pbf 与 .osmx）"));
            return;
        }
    }
    auto data = std::make_shared<osm::OsmData>();
    // Retain references while parsing to construct display geometry in this worker.
    data->summaryOnly = false;
    QString error;
    QElapsedTimer timer;
    timer.start();

    // [改动] 新增：解析前记录基线内存，用于计算本次解析的净增量（排除程序自身基线）
    const qint64 baselineBytes = currentWorkingSetBytes();

    int lastProgress = -1;
    const auto progress = [this, &lastProgress](int value) {
        if (value > lastProgress) { lastProgress = value; emit progressChanged(value); }
    };
    const auto onProgress = [&](double p) { progress(int(p * 55)); };
    bool ok = false;
    if (isOsmx) {
        // .osmx 无需"解析"，直接读取；进度/取消语义与解析器一致
        osm::io::OsmBinaryReader reader;
        ok = reader.read(file, *data, &error, onProgress, &m_cancel);
    } else {
        ok = parser->parse(file, *data, &error, onProgress, &m_cancel);
    }
    if (!ok) {
        emit failed(error.isEmpty() ? tr("解析失败") : error);
        return;
    }

    emit phaseChanged(tr("准备地图显示"));
    auto scene = app::buildMapScene(*data, &m_cancel, [&](double p) { progress(55 + int(p * 42)); });
    if (!scene) {
        emit failed(tr("解析已取消"));
        return;
    }
    emit phaseChanged(tr("整理统计信息")); progress(98);
    const QFileInfo after(m_path);
    if (sourceSize != after.size() || sourceModified != after.lastModified()) {
        emit failed(tr("读取期间源文件发生变化，请重新解析")); return;
    }
    auto summary = std::make_shared<osm::OsmData>();
    summary->summaryOnly = true;
    summary->summaryNodeCount = data->nodes.size();
    summary->summaryWayCount = data->ways.size();
    summary->summaryRelationCount = data->relations.size();
    summary->summaryTagKeyCounts = scene->tagKeyCounts;
    summary->nodeExtent = data->nodeExtent;
    summary->sourceFile = m_path;
    summary->bounds = scene->bounds.valid ? scene->bounds : data->bounds;
    osm::io::retainParsedData(m_path, data);
    data.reset();
    if (m_cancel.load()) { emit failed(tr("解析已取消")); return; }
    progress(100);
    // [改动] 新增：解析后计算本次解析的峰值内存净增量（峰值 - 基线，防止负数）
    const qint64 peakBytes = peakWorkingSetBytes();
    const qint64 netPeakBytes = (baselineBytes >= 0 && peakBytes >= 0)
                                    ? qMax<qint64>(0, peakBytes - baselineBytes)
                                    : -1;

    // [改动] 修改：finished 信号多传一个参数 netPeakBytes（解析内存占用，字节；-1 表示不可用）
    emit finished(std::move(summary), std::move(scene), timer.elapsed(), netPeakBytes);
    } catch (const std::exception &e) { emit failed(tr("解析或地图准备失败：%1").arg(QString::fromUtf8(e.what()))); }
}

void ParseWorker::cancel()
{
    m_cancel.store(true, std::memory_order_relaxed);
}
