// ============================================================================
// cleanworker.h —— GUI 后台「一键自动清洗」任务 CleanWorker
// 所属：src/app（osm_workbench 可执行目标）
//
// 作用：在子线程里完成一次完整的清洗流水线：取数据（工作区编辑快照或完整解析
//       源文件）→ 拓扑检查 → 清洗 → 复检 → 构建地图场景，最后把清洗后的数据、
//       复检报告与修复统计一起交给 AppController。
// 思路：形态照抄 TopologyWorker（QObject 工作对象、moveToThread、worker 在自己
//       线程里 deleteLater），进度按阶段切分并如实告诉用户当前在做什么。
//       为什么清洗前要先检查、清洗后还要再检查一次：检查是判定口径的唯一来源
//       （清洗只消费问题清单，不另写一套判据），而清洗是否真的生效只有再检一次
//       才能证明——界面拿复检结果替换旧报告，用户看到的「剩余问题」是清洗之后
//       的真实状态，而不是「原来有多少」。
//       问题明细上限刻意放大到 20 万条（默认的 2 万条是给面板表格用的）：省级
//       数据一次就能报出七万多条悬挂边，沿用 2 万会被截断，清洁程度就只能覆盖
//       前四分之一。超出上限时报告里置 truncated，界面据此提示「再运行一次」。
// 调用：AppController::runAutoClean() 创建并管理生命周期。
// ============================================================================

#pragma once

#include "algo/cleaner/topologyclean.h"
#include "algo/qa/topologycheck.h"
#include "algo/qa/attributecheck.h"
#include "algo/qa/qualityscore.h"
#include "mapscene.h"

#include <QObject>
#include <QString>

#include <atomic>
#include <memory>

class CleanWorker : public QObject
{
    Q_OBJECT
public:
    explicit CleanWorker(QObject *parent = nullptr);

    // 已有工作区编辑快照时直接用，避免清洗把之前的编辑成果丢掉
    void setData(std::shared_ptr<const osm::OsmData> data) { m_data = std::move(data); }
    void setSourceFile(const QString &path) { m_path = path; }
    void setQualityOptions(const osm::qa::QualityOptions &options) { m_qualityOptions = options; }
    void setCheckOptions(const osm::qa::TopologyOptions &options);
    void setCleanOptions(const osm::cleaner::CleanOptions &options);

public slots:
    void run();
    void cancel();

signals:
    void progressChanged(int percent);
    void phaseChanged(const QString &phase);
    // data：清洗后的完整数据；scene：对应地图场景；remaining：清洗后复检报告；
    // recheckMs：复检耗时（与整体耗时分开，界面上「检查耗时」显示的是这个数）
    void finished(std::shared_ptr<osm::OsmData> data, std::shared_ptr<const app::MapScene> scene,
                  std::shared_ptr<osm::qa::TopologyReport> remaining,
                  std::shared_ptr<osm::qa::AttributeReport> remainingAttributes,
                  std::shared_ptr<osm::cleaner::CleanReport> report, double recheckMs,
                  double elapsedMs, qint64 peakMemoryBytes,
                  std::shared_ptr<osm::qa::QualityComparison> quality);
    void failed(const QString &message);

private:
    std::shared_ptr<const osm::OsmData> m_data;
    QString m_path;
    osm::qa::QualityOptions m_qualityOptions;
    osm::qa::TopologyOptions m_checkOptions;
    osm::cleaner::CleanOptions m_cleanOptions;
    std::atomic_bool m_cancel{false};
};
