// ============================================================================
// exportworker.h —— GUI 后台导出任务 ExportWorker
// 所属：src/app（osm_workbench 可执行目标）
//
// 作用：声明 run()（读取源数据并按输出后缀写出 .osmx/.json/.osmnav）与 cancel()；
//       exportFinished/exportFailed 信号回报结果、耗时与失败原因。
// 思路：与 ParseWorker 同样的工作对象模式；导出在后台全量解析 + 原子写，
//       GUI 不冻结、可取消。
// 调用：AppController::exportTo() 创建并管理生命周期。
// ============================================================================

#pragma once

#include <QObject>
#include <QString>
#include <QStringList>

#include <atomic>
#include "data/osm/osmdata.h"
#include "io/format/navdatabase.h"
#include <memory>

// 导出工作对象：在后台线程全量解析源文件，并导出为 .osmx、.json 或 .osmnav。
// 与 ParseWorker 的区别：不做 summaryOnly——导出需要完整要素数据。
// 生命周期：由 AppController 经 moveToThread 使用；测试中可直接同步调用 run()。
class ExportWorker : public QObject
{
    Q_OBJECT
public:
    explicit ExportWorker(QObject *parent = nullptr);

    void setSourceFile(const QString &path);
    void setSourceFiles(const QStringList &paths);
    void setSnapshots(const QHash<QString, std::shared_ptr<const osm::OsmData>> &data) { m_snapshots = data; }
    void setOutputFile(const QString &path);
    void setPostgresTarget(const osm::nav::PostgresImportOptions &options);

public slots:
    void run();
    void cancel();

signals:
    void progressChanged(int percent);
    // nodes/ways/relations 是真正写进文件的要素数量，workspaceLayers 是其中来自
    // 工作区快照（编辑/自动清洗结果）的图层数。用户「清洗完导出，怎么确认拿到
    // 的是洗过的数据」只能靠这两个数字说话，所以一并回传
    void exportFinished(const QString &outputPath, double elapsedMs, qint64 nodes,
                        qint64 ways, qint64 relations, int workspaceLayers);
    void exportFailed(const QString &message);

private:
    QHash<QString, std::shared_ptr<const osm::OsmData>> m_snapshots;
    QStringList m_sourcePaths;
    QString m_outputPath;
    bool m_postgresTarget = false;
    osm::nav::PostgresImportOptions m_postgresOptions;
    std::atomic_bool m_cancel{false};
};
// ============================================================================
// exportworker.h —— GUI 后台导出任务 ExportWorker
// 所属：src/app（osm_workbench 可执行目标）
//
// 作用：声明 run()（读取源数据并按输出后缀写出 .osmx/.json/.osmnav）与 cancel()；
//       exportFinished/exportFailed 信号回报结果、耗时与失败原因。
// 思路：与 ParseWorker 同样的工作对象模式；导出在后台全量解析 + 原子写，
//       GUI 不冻结、可取消。
// 调用：AppController::exportTo() 创建并管理生命周期。
// ============================================================================

#pragma once

#include <QObject>
#include <QString>
#include <QStringList>

#include <atomic>
#include "data/osm/osmdata.h"
#include <memory>
#include <optional>
#include "io/format/spatialexport.h"

// 导出工作对象：在后台线程全量解析源文件，并导出为 .osmx、.json 或 .osmnav。
// 与 ParseWorker 的区别：不做 summaryOnly——导出需要完整要素数据。
// 生命周期：由 AppController 经 moveToThread 使用；测试中可直接同步调用 run()。
class ExportWorker : public QObject
{
    Q_OBJECT
public:
    explicit ExportWorker(QObject *parent = nullptr);

    void setSourceFile(const QString &path);
    void setSourceFiles(const QStringList &paths);
    void setSnapshots(const QHash<QString, std::shared_ptr<const osm::OsmData>> &data) { m_snapshots = data; }
    void setSpatialTarget(const osm::io::SpatialTarget &target) { m_target = target; }
    void setLayerCrs(const QHash<QString, QString> &crs) { m_crs = crs; }
    void setOutputFile(const QString &path);

public slots:
    void run();
    void cancel();

signals:
    void reportReady(const QString &report);
    void progressChanged(int percent);
    // nodes/ways/relations 是真正写进文件的要素数量，workspaceLayers 是其中来自
    // 工作区快照（编辑/自动清洗结果）的图层数。用户「清洗完导出，怎么确认拿到
    // 的是洗过的数据」只能靠这两个数字说话，所以一并回传
    void exportFinished(const QString &outputPath, double elapsedMs, qint64 nodes,
                        qint64 ways, qint64 relations, int workspaceLayers);
    void exportFailed(const QString &message);

private:
    QHash<QString, std::shared_ptr<const osm::OsmData>> m_snapshots;
    std::optional<osm::io::SpatialTarget> m_target;
    QHash<QString, QString> m_crs;
    QStringList m_sourcePaths;
    QString m_outputPath;
    std::atomic_bool m_cancel{false};
};
