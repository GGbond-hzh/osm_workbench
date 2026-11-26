// ============================================================================
// reprojectworker.h —— GUI 后台「重投影图层」任务（对应 QGIS 的 Reproject Layer）
// 所属：src/app（osm_workbench 可执行目标）
//
// 作用：把一个文件图层的数据整体换算到目标坐标系（core::crsCatalog 中的任意
//       地理/投影 CRS），产出一份**完整**的内存数据和一个完整显示场景，交给
//       AppController 登记成只读图层；导出是之后由用户单独触发的动作。
// 思路：与 QGIS 的「重投影图层」一致——先得到新图层，再决定要不要落盘。
//       坐标一律换成目标坐标存进 OsmData（投影坐标系是米制值），显示场景由
//       MapPointMapper 反算回经纬度，因为画布只有经纬度概念。
//       数据来源按「工作区快照 → 最近一次解析缓存 → 重新解析」取，避免为了
//       一次换算把上千万节点重新读一遍。
// 调用：AppController::reprojectLayer() 创建并管理生命周期；测试里可同步 run()。
// ============================================================================

#pragma once

#include "mapscene.h"

#include "data/osm/osmdata.h"

#include <QMetaType>
#include <QObject>
#include <QString>

#include <atomic>
#include <memory>

namespace app {

/** 一次重投影的产物：目标坐标数据和完整显示场景。 */
struct ReprojectResult
{
    QString sourcePath;       ///< 源图层路径
    QString crsAuthId;        ///< 目标坐标系标识："GCJ02" / "EPSG:32650" …
    QString crsName;          ///< 目标坐标系显示名
    bool projected = false;   ///< true = 平面坐标（米），false = 经纬度（度）
    qint64 nodeCount = 0;
    qint64 wayCount = 0;
    qint64 relationCount = 0;
    qint64 clampedCount = 0;  ///< Web 墨卡托纬度超限被截断的节点数
    double elapsedMs = 0.0;
    qint64 peakMemoryBytes = -1;   ///< 进程历史峰值工作集（与解析/拓扑同一口径）
    std::shared_ptr<const MapScene> scene;      ///< 完整场景（不抽样）
    std::shared_ptr<const osm::OsmData> data;   ///< 目标坐标数据，导出时使用
};

} // namespace app

Q_DECLARE_METATYPE(app::ReprojectResult)

class ReprojectWorker : public QObject
{
    Q_OBJECT
public:
    explicit ReprojectWorker(QObject *parent = nullptr);

    void setSourceFile(const QString &path);
    /** 工作区快照（编辑/自动清洗结果）；非空时优先于缓存与源文件。 */
    void setSnapshot(const std::shared_ptr<const osm::OsmData> &data);
    /** 目标坐标系标识（core::crsCatalog 里的 authId）。 */
    void setTargetCrs(const QString &authId);

public slots:
    void run();
    void cancel();

signals:
    void progressChanged(int percent);
    /** 完成：完整场景与目标坐标数据一并交回，接收方负责持有。 */
    void finished(const app::ReprojectResult &result);
    void failed(const QString &message);

private:
    QString m_sourcePath;
    std::shared_ptr<const osm::OsmData> m_snapshot;
    QString m_targetCrs = QStringLiteral("GCJ02");
    std::atomic_bool m_cancel{false};
};
