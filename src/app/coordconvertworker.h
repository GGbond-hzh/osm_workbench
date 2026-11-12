// ============================================================================
// coordconvertworker.h —— GUI 后台「整层坐标转换」任务
// 所属：src/app（osm_workbench 可执行目标）
//
// 作用：把一个图层（.osm/.pbf/.osmx，或工作区里已编辑/已清洗的快照）的全部
//       节点按目标基准面或 Web 墨卡托转换，写成点表 CSV；同时生成一份有上限
//       的显示快照（app::CoordOverlay），供完成后叠加到中心地图；回报进度、
//       节点数、偏移量与截断计数，失败/取消走 failed。
// 思路：与 ExportWorker 同样的工作对象模式——转换在后台线程跑，GUI 不冻结、
//       可取消；数据源优先用工作区快照，没有快照才回源文件重新解析（大文件的
//       解析结果在 GUI 里是 summaryOnly，不保留节点，必须重新读一遍）。
//       拼行用 snprintf：千万级节点上 QString::arg 会把 25 s 拖成 8 min。
//       显示快照按步长抽样（省份级文件上千万节点不可能整份再复制进画布），
//       抽样规则固定、可复现；完整结果始终以 CSV 为准。
// 调用：AppController::convertLayerTo() 创建并管理生命周期；测试里可同步 run()。
// ============================================================================

#pragma once

#include "data/osm/osmdata.h"
#include "mapscene.h"

#include <QMetaType>
#include <QObject>
#include <QString>

#include <atomic>
#include <memory>

namespace app {

/**
 * 一次整层转换生成的「只读显示快照」。
 *
 * 为什么不把转换结果写成 OSM 文件再解析：OSM 的 lat/lon 语义固定为 WGS84，
 * 把 GCJ02/BD09 写进去会让下游静默用错坐标。这里只构造画布用的 MapScene，
 * 不落地、不参与导出/检查，完整数值仍在 CSV 里。
 */
struct CoordOverlay
{
    QString name;        ///< 图层名，如「sample.osm → GCJ02」
    QString details;     ///< 图层提示：来源、抽样情况、CSV 路径
    QString crsText;     ///< 目标坐标描述：GCJ02 / BD09 / WGS84 / EPSG:3857
    qint64 nodeCount = 0;   ///< 实际转换的节点总数
    qint64 shownPoints = 0; ///< 画布上绘制的节点数（抽样后）
    qint64 shownWays = 0;   ///< 画布上绘制的路径数（抽样后）
    bool sampled = false;   ///< true = 显示的是抽样结果，不是全量
    std::shared_ptr<const MapScene> scene;
};

} // namespace app

Q_DECLARE_METATYPE(app::CoordOverlay)

class CoordConvertWorker : public QObject
{
    Q_OBJECT
public:
    /** 转换类型：基准面互转，或经纬度 → EPSG:3857。 */
    enum class Mode { Datum, Mercator };

    explicit CoordConvertWorker(QObject *parent = nullptr);

    void setSourceFile(const QString &path);
    /** 工作区快照（编辑/自动清洗结果）；非空时优先于源文件。 */
    void setSnapshot(const std::shared_ptr<const osm::OsmData> &data);
    void setMode(Mode mode);
    /** core::GeoDatum 的整数值；Mercator 模式忽略。 */
    void setDatums(int from, int to);
    void setOutputFile(const QString &path);

public slots:
    void run();
    void cancel();

signals:
    void progressChanged(int percent);
    /**
     * 显示快照在 finished 之前发出；建不出场景（空数据/取消）时不发。
     * 与 finished 同一线程同一顺序，接收方可以先用它准备图层。
     */
    void overlayReady(const app::CoordOverlay &overlay);
    /**
     * clamped 只在投影模式有意义；offset 范围只在基准面模式有意义。
     * peakMemoryBytes 是任务结束时的进程历史峰值工作集（含解析与 GUI 自身开销），
     * 与解析/清洗/拓扑检验的「峰值内存」同一口径；取不到时为 -1。
     */
    void finished(const QString &path, qint64 nodes, double elapsedMs,
                  double minOffsetMeters, double maxOffsetMeters, qint64 clamped,
                  qint64 peakMemoryBytes);
    void failed(const QString &message);

private:
    QString m_sourcePath;
    std::shared_ptr<const osm::OsmData> m_snapshot;
    Mode m_mode = Mode::Datum;
    int m_fromDatum = 0;   // core::GeoDatum::Wgs84
    int m_toDatum = 1;     // core::GeoDatum::Gcj02
    QString m_outputPath;
    std::atomic_bool m_cancel{false};
};
