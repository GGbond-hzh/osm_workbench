// ============================================================================
// parseworker.h —— GUI 后台解析任务 ParseWorker
// 所属：src/app（osm_workbench 可执行目标）
//
// 作用：声明 run()（在子线程执行解析并回报进度/结果）与 cancel()（置原子
//       取消标志）；finished 信号携带 shared_ptr<OsmData>、耗时与净峰值内存。
// 思路：QObject 工作对象模式——由控制器 moveToThread 后经 started 信号触发；
//       为了只做概览，解析时强制 summaryOnly（不保留要素，内存与数据量解耦）。
// 调用：AppController::parse() 创建并管理生命周期。
// ============================================================================

#pragma once

#include <QObject>
#include <QString>

#include <atomic>
#include <memory>

namespace osm {
class OsmData;
}

class ParseWorker : public QObject
{
    Q_OBJECT
public:
    explicit ParseWorker(QObject *parent = nullptr);

    void setSourceFile(const QString &path);

public slots:
    void run();
    void cancel();

signals:
    void progressChanged(int percent);
    // [改动] 修改：finished 信号新增参数 peakMemoryBytes（本次解析内存占用，字节；-1 表示不可用）
    void finished(std::shared_ptr<osm::OsmData> data, double elapsedMs, qint64 peakMemoryBytes);
    void failed(const QString &message);

private:
    QString m_path;
    std::atomic_bool m_cancel{false};
};
