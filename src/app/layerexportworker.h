// ============================================================================
// layerexportworker.h —— 把内存里的重投影图层写到磁盘
// 所属：src/app（osm_workbench 可执行目标）
//
// 作用：按输出后缀把 ReprojectWorker 产出的目标坐标数据写成 .csv 点表，
//       或 .osmx / .json 中间格式；回报进度、要素数、耗时与峰值内存。
// 思路：重投影与导出是两步（与 QGIS「先得到图层，再 Save Features As」一致），
//       所以导出单独一个工作对象，可以反复导出同一张图层而不必重新换算。
//       千万级节点写盘要几十秒，必须离开 GUI 线程。
// 调用：AppController::exportVectorLayer() 创建；测试里可同步 run()。
// ============================================================================

#pragma once

#include "data/osm/osmdata.h"

#include <QObject>
#include <QString>

#include <atomic>
#include <memory>

class LayerExportWorker : public QObject
{
    Q_OBJECT
public:
    explicit LayerExportWorker(QObject *parent = nullptr);

    /** 目标坐标的数据（由 ReprojectResult 持有，导出期间不复制）。 */
    void setData(const std::shared_ptr<const osm::OsmData> &data);
    /** 目标坐标系标识（如 "EPSG:32650"），用于 CSV 表头。 */
    void setCrsText(const QString &crsText);
    /** 该坐标系是否是投影平面坐标（决定 CSV 写经纬度还是 E/N）。 */
    void setProjected(bool projected);
    void setOutputFile(const QString &path);
    /** 源文件路径：禁止导出时覆盖它（派生图层不应把源数据写成点表）。 */
    void setProtectedPath(const QString &path);

public slots:
    void run();
    void cancel();

signals:
    void progressChanged(int percent);
    void finished(const QString &path, qint64 nodes, qint64 ways, qint64 relations,
                  double elapsedMs, qint64 peakMemoryBytes);
    void failed(const QString &message);

private:
    std::shared_ptr<const osm::OsmData> m_data;
    QString m_crsText;
    bool m_projected = false;
    QString m_outputPath;
    QString m_protectedPath;
    std::atomic_bool m_cancel{false};
};
