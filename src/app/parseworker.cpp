// ============================================================================
// parseworker.cpp —— ParseWorker 实现：后台解析 + 峰值内存测量
// 所属：src/app（osm_workbench 可执行目标）
//
// 作用：run() 打开文件 → .osmx 走 OsmBinaryReader、其余经工厂创建解析器 →
//       summaryOnly 读取/解析（进度转信号）→ 用 psapi 计算"净峰值内存"
//       （峰值 − 解析前基线）→ 发 finished。
// 思路：内存测量限定 Windows（Q_OS_WIN），其他平台返回 -1 不影响功能；
//       失败与取消路径都发 failed 信号，由控制器统一展示。
// 调用：由 QThread::started 触发 run()；结果经信号回 AppController。
// ============================================================================

#include "parseworker.h"
#include "io/format/osmbinaryreader.h"
#include "data/osm/osmdata.h"
#include "io/parser/osmparser.h"

#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>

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
    // 当前 QML 界面仅显示概览和标签分布，不需要持久化所有几何要素。
    data->summaryOnly = true;
    QString error;
    QElapsedTimer timer;
    timer.start();

    // [改动] 新增：解析前记录基线内存，用于计算本次解析的净增量（排除程序自身基线）
    const qint64 baselineBytes = currentWorkingSetBytes();

    const auto onProgress = [this](double p) { emit progressChanged(int(p * 100.0)); };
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

    // [改动] 新增：解析后计算本次解析的峰值内存净增量（峰值 - 基线，防止负数）
    const qint64 peakBytes = peakWorkingSetBytes();
    const qint64 netPeakBytes = (baselineBytes >= 0 && peakBytes >= 0)
                                    ? qMax<qint64>(0, peakBytes - baselineBytes)
                                    : -1;

    // [改动] 修改：finished 信号多传一个参数 netPeakBytes（解析内存占用，字节；-1 表示不可用）
    emit finished(std::move(data), timer.elapsed(), netPeakBytes);
}

void ParseWorker::cancel()
{
    m_cancel.store(true, std::memory_order_relaxed);
}
