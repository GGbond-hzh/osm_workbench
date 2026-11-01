// ============================================================================
// cleanworker.cpp —— CleanWorker 实现：检查 → 清洗 → 复检 → 地图场景
// 所属：src/app（osm_workbench 可执行目标）
//
// 作用：run() 取数据（工作区快照优先，否则完整解析源文件）→ qa::checkTopology
//       拿到问题清单 → cleaner::cleanTopology 落地修复 → 对清洗结果再检查一次
//       → buildMapScene 生成可显示的场景 → 发 finished。
// 思路：四个阶段的进度按 40 / 15 / 25 / 10 / 10 切分，解析占比最大是因为它
//       最慢（省级 PBF 要几十秒）。清洗前把检查报告显式 reset：两份明细同时驻留
//       在内存里是最没必要的峰值（每类上限 20 万条），而复检只需要清洗后的数据。
//       取消标志同时交给解析器、检查函数与清洗函数——用户点取消时必须能中断
//       当前阶段，而不是等整件事做完。
// 调用：由 QThread::started 触发 run()；结果经信号回 AppController。
// ============================================================================

#include "cleanworker.h"

#include "data/osm/osmdata.h"
#include "algo/cleaner/attributeclean.h"
#include "io/datacache.h"

#include <QElapsedTimer>

#include <algorithm>
#include <exception>
#include <memory>

#ifdef Q_OS_WIN
#include <windows.h> // 必须先于 psapi.h（后者依赖 WINAPI/BOOL 定义）
#include <psapi.h>
#endif

namespace {

// 单类问题明细的上限。省域数据实测悬挂边七万余条，取 20 万足以一次洗完；
// 这个值只影响「本次能洗多少条」，不影响检查计数（计数始终是全量）
constexpr int kIssueLimit = 200000;

// 各阶段在总进度里的区间
constexpr int kParseEnd = 40;
constexpr int kCheckEnd = 55;
constexpr int kCleanEnd = 72;
constexpr int kAttributeCheckEnd = 78;
constexpr int kAttributeCleanEnd = 84;
constexpr int kRecheckEnd = 94;

qint64 currentWorkingSetBytes()
{
#ifdef Q_OS_WIN
    PROCESS_MEMORY_COUNTERS pmc{};
    if (GetProcessMemoryInfo(GetCurrentProcess(), &pmc, sizeof(pmc)))
        return static_cast<qint64>(pmc.WorkingSetSize);
#endif
    return -1;
}

qint64 peakWorkingSetBytes()
{
#ifdef Q_OS_WIN
    PROCESS_MEMORY_COUNTERS pmc{};
    if (GetProcessMemoryInfo(GetCurrentProcess(), &pmc, sizeof(pmc)))
        return static_cast<qint64>(pmc.PeakWorkingSetSize);
#endif
    return -1;
}

// 把 [offset, offset + span) 的 0..1 归一化进度映射到总进度区间。
// 刻意不写 std::min/std::max：本文件在 Windows 下先包含了 <windows.h>，
// 它的 min/max 宏会让 std::max(0.0, ...) 直接编译失败
int scaled(double ratio, int offset, int span)
{
    if (ratio < 0.0)
        ratio = 0.0;
    if (ratio > 1.0)
        ratio = 1.0;
    return offset + int(ratio * span);
}

} // namespace

CleanWorker::CleanWorker(QObject *parent)
    : QObject(parent)
{
    qRegisterMetaType<std::shared_ptr<osm::qa::QualityComparison>>();
    m_checkOptions.maxIssuesPerType = kIssueLimit;
    // 吸附半径必须与检查的邻域半径一致：检查判定「确认断链」的依据就是这个
    // 半径内存在其他道路，两者的数字一旦不一致，就会出现「确认了却吸不到」
    m_cleanOptions.snapToleranceMeters = m_checkOptions.danglingNearbyMeters;
    // 并点半径必须与重复阈值一致：投影点落在既有顶点 0.05 m 内才并点的旧口径
    // 会在顶点旁插出一对间距不足阈值的节点，复检立刻报成重复组
    m_cleanOptions.joinVertexMeters = m_checkOptions.duplicateToleranceMeters;
}

void CleanWorker::setCheckOptions(const osm::qa::TopologyOptions &options)
{
    m_checkOptions = options;
    m_checkOptions.maxIssuesPerType = kIssueLimit;
    m_cleanOptions.snapToleranceMeters = m_checkOptions.danglingNearbyMeters;
    m_cleanOptions.joinVertexMeters = m_checkOptions.duplicateToleranceMeters;
}

void CleanWorker::setCleanOptions(const osm::cleaner::CleanOptions &options)
{
    m_cleanOptions = options;
}

void CleanWorker::run()
{
    const auto fail = [this](const QString &message) {
        emit failed(m_cancel.load() ? tr("清洗已取消") : message);
    };

    try {
        QElapsedTimer timer;
        timer.start();
        const qint64 baseline = currentWorkingSetBytes();
        int last = -1;
        const auto progress = [this, &last](int p) {
            if (p > last) {
                last = p;
                emit progressChanged(p);
            }
        };

        // ---- 阶段 1：取数据（工作区编辑快照优先）----
        QString error;
        std::shared_ptr<const osm::OsmData> data =
            m_data ? m_data
                   : osm::io::loadAnalysisData(m_path, &error,
                                               [&](double p) { progress(scaled(p, 0, kParseEnd)); },
                                               &m_cancel,
                                               [this](const QString &phase) { emit phaseChanged(phase); });
        if (!data) {
            fail(error.isEmpty() ? tr("无法读取源文件") : error);
            return;
        }

        // ---- 阶段 2：检查（判定口径的唯一来源）----
        emit phaseChanged(tr("检测拓扑问题"));
        auto report = std::make_shared<osm::qa::TopologyReport>(
            osm::qa::checkTopology(*data, m_checkOptions,
                                   [&](double p) { progress(scaled(p, kParseEnd, kCheckEnd - kParseEnd)); },
                                   &m_cancel));
        if (!report->ok() || m_cancel.load()) {
            fail(report->error);
            return;
        }

        auto quality = std::make_shared<osm::qa::QualityComparison>();
        osm::qa::AttributeOptions scoreAttributeOptions;
        scoreAttributeOptions.maxDetailsPerType = 0;
        const auto scoreAttributes = osm::qa::checkAttributes(*data, scoreAttributeOptions, {}, &m_cancel);
        quality->before = osm::qa::scoreQuality(*data, *report, scoreAttributes, m_qualityOptions, &m_cancel);
        if (m_cancel.load()) { fail({}); return; }

        // ---- 阶段 3：清洗 ----
        emit phaseChanged(tr("删除孤立节点、合并重复节点、吸附悬挂端点"));
        osm::cleaner::CleanResult cleaned =
            osm::cleaner::cleanTopology(*data, *report, m_cleanOptions,
                                        [&](double p) { progress(scaled(p, kCheckEnd, kCleanEnd - kCheckEnd)); },
                                        &m_cancel);
        // 源快照与清洗前报告都到此为止：复检只需要清洗后的数据，两份二十万条的
        // 明细同时留在内存里没有任何收益
        report.reset();
        data.reset();
        if (!cleaned.report.ok() || m_cancel.load()) {
            fail(cleaned.report.error);
            return;
        }

        // ---- 阶段 4：道路属性检查与安全清洗 ----
        emit phaseChanged(tr("检测道路名称与单行标识"));
        osm::qa::AttributeOptions attributeOptions;
        attributeOptions.maxDetailsPerType = kIssueLimit;
        auto beforeAttributes = std::make_shared<osm::qa::AttributeReport>(
            osm::qa::checkAttributes(*cleaned.data, attributeOptions,
                [&](double p) { progress(scaled(p, kCleanEnd, kAttributeCheckEnd - kCleanEnd)); },
                &m_cancel));
        if (!beforeAttributes->ok() || m_cancel.load()) {
            fail(beforeAttributes->error);
            return;
        }
        emit phaseChanged(tr("补全多语言主名称并修正单行标签"));
        const auto attributeStats = osm::cleaner::cleanAttributesInPlace(
            *cleaned.data, *beforeAttributes, {},
            [&](double p) { progress(scaled(p, kAttributeCheckEnd, kAttributeCleanEnd - kAttributeCheckEnd)); },
            &m_cancel);
        beforeAttributes.reset();
        if (!attributeStats.ok() || m_cancel.load()) {
            fail(attributeStats.error);
            return;
        }
        cleaned.report.promotedMultilingualNames = attributeStats.promotedMultilingualNames;
        cleaned.report.normalizedOnewayTags = attributeStats.normalizedOnewayTags;
        cleaned.report.fixedRoundaboutOneway = attributeStats.roundaboutOnewayFixed;
        cleaned.report.fixedMotorwayOneway = attributeStats.motorwayOnewayFixed;

        // ---- 阶段 5：拓扑与道路属性一起复检，形成完整的当前快照 ----
        emit phaseChanged(tr("复检清洗结果"));
        QElapsedTimer recheckTimer;
        recheckTimer.start();
        auto remaining = std::make_shared<osm::qa::TopologyReport>(
            osm::qa::checkTopology(*cleaned.data, m_checkOptions,
                                   [&](double p) { progress(scaled(p, kAttributeCleanEnd, 6)); },
                                   &m_cancel));
        const double recheckMs = recheckTimer.elapsed();
        if (!remaining->ok() || m_cancel.load()) {
            fail(remaining->error);
            return;
        }
        auto remainingAttributes = std::make_shared<osm::qa::AttributeReport>(
            osm::qa::checkAttributes(*cleaned.data, attributeOptions,
                [&](double p) { progress(scaled(p, 90, kRecheckEnd - 90)); },
                &m_cancel));
        if (!remainingAttributes->ok() || m_cancel.load()) {
            fail(remainingAttributes->error);
            return;
        }

        emit phaseChanged(tr("计算清洗后的四维质量评分"));
        quality->after = osm::qa::scoreQuality(*cleaned.data, *remaining, *remainingAttributes,
                                             m_qualityOptions, &m_cancel);
        if (m_cancel.load()) { fail({}); return; }

        // ---- 阶段 6：地图场景 ----
        emit phaseChanged(tr("更新地图"));
        auto scene = app::buildMapScene(*cleaned.data, &m_cancel,
                                       [&](double p) { progress(scaled(p, kRecheckEnd, 100 - kRecheckEnd)); });
        if (!scene || m_cancel.load()) {
            fail(tr("清洗已完成，但地图准备未完成，结果未应用。"));
            return;
        }

        const qint64 peak = peakWorkingSetBytes();
        const qint64 net = baseline >= 0 && peak >= 0 ? qMax<qint64>(0, peak - baseline) : -1;
        progress(100);
        emit finished(std::move(cleaned.data), std::move(scene), std::move(remaining),
                      std::move(remainingAttributes),
                      std::make_shared<osm::cleaner::CleanReport>(cleaned.report), recheckMs,
                      timer.elapsed(), net, std::move(quality));
    } catch (const std::exception &e) {
        fail(tr("自动清洗失败：%1").arg(QString::fromUtf8(e.what())));
    }
}

void CleanWorker::cancel()
{
    m_cancel.store(true, std::memory_order_relaxed);
}
