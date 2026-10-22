// ============================================================================
// topologyworker.cpp —— TopologyWorker 实现：完整解析 + 拓扑检查
// 所属：src/app（osm_workbench 可执行目标）
//
// 作用：run() 打开文件 → .osmx 走 OsmBinaryReader、其余经工厂创建解析器 →
//       强制 summaryOnly = false 完整读入 → qa::checkTopology 三项一次算完 →
//       发 finished（带报告、耗时与净峰值内存）。
// 思路：进度分两段，解析 0~50%、检查 50~100%，两段都直接复用各自的回调，
//       不需要额外的节流——上游本身已经限流。
//       取消标志同时交给解析器与检查函数：用户点取消时必须能中断当前阶段，
//       而不是只等整件事做完。
// 调用：由 QThread::started 触发 run()；报告经信号回 AppController。
// ============================================================================

#include "topologyworker.h"
#include "io/datacache.h"
#include <exception>

#include "io/format/osmbinaryreader.h"
#include "data/osm/osmdata.h"
#include "io/parser/osmparser.h"

#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>

// 解析阶段占总进度的比例，其余留给检查阶段
static constexpr double kParseProgressShare = 0.5;

#ifdef Q_OS_WIN
#include <windows.h> // 必须先于 psapi.h（后者依赖 WINAPI/BOOL 定义）
#include <psapi.h>
#endif

// 当前进程工作集大小（字节），失败返回 -1
static qint64 currentWorkingSetBytes()
{
#ifdef Q_OS_WIN
    PROCESS_MEMORY_COUNTERS pmc{};
    if (GetProcessMemoryInfo(GetCurrentProcess(), &pmc, sizeof(pmc)))
        return static_cast<qint64>(pmc.WorkingSetSize);
#endif
    return -1;
}

// 当前进程历史峰值工作集大小（字节），失败返回 -1
static qint64 peakWorkingSetBytes()
{
#ifdef Q_OS_WIN
    PROCESS_MEMORY_COUNTERS pmc{};
    if (GetProcessMemoryInfo(GetCurrentProcess(), &pmc, sizeof(pmc)))
        return static_cast<qint64>(pmc.PeakWorkingSetSize);
#endif
    return -1;
}

TopologyWorker::TopologyWorker(QObject *parent)
    : QObject(parent)
{
}

void TopologyWorker::setSourceFile(const QString &path)
{
    m_path = path;
}

void TopologyWorker::setOptions(const osm::qa::TopologyOptions &options)
{
    m_options = options;
}

void TopologyWorker::run()
{
    const auto fail = [this](const QString &message) { emit failed(m_cancel.load() ? tr("检查已取消") : message); };
    try {
        QElapsedTimer timer; timer.start();
        const qint64 baseline = currentWorkingSetBytes();
        int last = -1;
        const auto progress = [this, &last](int p) { if (p > last) { last = p; emit progressChanged(p); } };
        QString error;
        auto data = m_data ? m_data : osm::io::loadAnalysisData(m_path, &error, [&](double p) { progress(int(p * 50)); }, &m_cancel,
            [this](const QString &phase) { emit phaseChanged(phase); });
        if (!data) { fail(error); return; }
        emit phaseChanged(tr("检查悬挂边、孤立节点与重复节点"));
        auto report = std::make_shared<osm::qa::TopologyReport>(osm::qa::checkTopology(*data, m_options,
            [&](double p) { progress(50 + int(p * 49)); }, &m_cancel));
        if (!report->ok() || m_cancel.load()) { fail(report->error); return; }
        data.reset();
        const auto peak = peakWorkingSetBytes();
        const auto net = baseline >= 0 && peak >= 0 ? qMax<qint64>(0, peak - baseline) : -1;
        progress(100); emit finished(std::move(report), timer.elapsed(), net);
    } catch (const std::exception &e) { fail(tr("拓扑检查失败：%1").arg(QString::fromUtf8(e.what()))); }
}

void TopologyWorker::cancel()
{
    m_cancel.store(true, std::memory_order_relaxed);
}
