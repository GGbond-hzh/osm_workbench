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
    QFile file(m_path);
    if (!file.open(QIODevice::ReadOnly)) {
        emit failed(tr("无法打开文件: %1").arg(file.errorString()));
        return;
    }

    const QString suffix = QFileInfo(m_path).suffix().toLower();
    const bool isOsmx = (suffix == QLatin1String("osmx"));
    std::unique_ptr<osm::OsmParser> parser;
    if (!isOsmx) {
        parser = osm::OsmParser::createForPath(m_path);
        if (!parser) {
            emit failed(tr("不支持的文件格式（支持 .osm、.pbf 与 .osmx）"));
            return;
        }
    }

    auto data = std::make_shared<osm::OsmData>();
    // 关键：拓扑检查要在完整要素上做，不能沿用 ParseWorker 的汇总模式。
    // checkTopology 碰到 summaryOnly 数据会直接报错，这里是那次报错的正面预防。
    data->summaryOnly = false;

    QString error;
    QElapsedTimer timer;
    timer.start();
    const qint64 baselineBytes = currentWorkingSetBytes();

    const auto parseProgress = [this](double p) {
        emit progressChanged(int(p * kParseProgressShare * 100.0));
    };
    bool ok = false;
    if (isOsmx) {
        osm::io::OsmBinaryReader reader;
        ok = reader.read(file, *data, &error, parseProgress, &m_cancel);
    } else {
        ok = parser->parse(file, *data, &error, parseProgress, &m_cancel);
    }
    if (!ok) {
        emit failed(error.isEmpty() ? tr("解析失败") : error);
        return;
    }
    // 解析完成后源文件本身可以关掉了：后面全部在内存里的数据上做
    file.close();

    const auto checkProgress = [this](double p) {
        emit progressChanged(int((kParseProgressShare + (1.0 - kParseProgressShare) * p) * 100.0));
    };
    auto report = std::make_shared<osm::qa::TopologyReport>(
        osm::qa::checkTopology(*data, m_options, checkProgress, &m_cancel));

    // 报告已经装好了问题明细与计数，完整要素不再需要，尽早释放——省级数据下
    // 这一份 OsmData 就是上 GB 的内存，留到线程结束时才放没有意义
    data.reset();

    if (!report->ok()) {
        emit failed(report->error);
        return;
    }

    const qint64 peakBytes = peakWorkingSetBytes();
    const qint64 netPeakBytes = (baselineBytes >= 0 && peakBytes >= 0)
                                    ? qMax<qint64>(0, peakBytes - baselineBytes)
                                    : -1;
    emit progressChanged(100);
    emit finished(std::move(report), timer.elapsed(), netPeakBytes);
}

void TopologyWorker::cancel()
{
    m_cancel.store(true, std::memory_order_relaxed);
}
