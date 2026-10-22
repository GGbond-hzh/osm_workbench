// ============================================================================
// topologyworker.h —— GUI 后台拓扑检查任务 TopologyWorker
// 所属：src/app（osm_workbench 可执行目标）
//
// 作用：声明 run()（在子线程里完整解析源文件并跑一次拓扑检查）与 cancel()
//       （置原子取消标志）；finished 信号携带 TopologyReport、耗时与净峰值内存。
// 思路：形态照抄 parseworker——QObject 工作对象、moveToThread 后由 started 触发、
//       worker 在自己线程里 deleteLater。
//       与 ParseWorker 的关键差别：ParseWorker 为了省内存读的是汇总模式
//       （summaryOnly，不含任何要素），而拓扑检查必须拿到完整要素，所以这里
//       显式设 summaryOnly = false 并完整读一遍源文件。界面因此会在点下检查
//       命令后再花一次完整的解析时间——进度条分两段（解析 0~50%、检查 50~100%）
//       把这个代价如实告诉用户，而不是让它看起来像卡住了。
//       三项检查一次算完：既然完整解析的代价已经付了，就顺手把三项都跑掉并缓存，
//       三个菜单命令只是切换面板标签页，不再重复解析。
// 调用：AppController::runTopology() 创建并管理生命周期。
// ============================================================================

#pragma once

#include "algo/qa/topologycheck.h"

#include <QObject>
#include <QString>

#include <atomic>
#include <memory>

class TopologyWorker : public QObject
{
    Q_OBJECT
public:
    explicit TopologyWorker(QObject *parent = nullptr);

    void setData(std::shared_ptr<const osm::OsmData> data) { m_data = std::move(data); }
    void setSourceFile(const QString &path);
    void setOptions(const osm::qa::TopologyOptions &options);

public slots:
    void run();
    void cancel();

signals:
    void progressChanged(int percent);
    void phaseChanged(const QString &phase);
    // [改动] 新增：拓扑检查完成，report 为三项检查的全量结果
    void finished(std::shared_ptr<osm::qa::TopologyReport> report, double elapsedMs,
                  qint64 peakMemoryBytes);
    void failed(const QString &message);

private:
    std::shared_ptr<const osm::OsmData> m_data;
    QString m_path;
    osm::qa::TopologyOptions m_options;
    std::atomic_bool m_cancel{false};
};
