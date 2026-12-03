// ============================================================================
// batchprocessworker.h —— 多文件/多图层批量处理任务
// 所属：src/app（osm_workbench 可执行目标）
//
// 作用：对用户勾选的多个文件图层依次执行同一套流程：读取、拓扑检查、道路
//       属性检查、四维质量评分、自动清洗、坐标转换，并按需另存处理结果。
// 思路：复用单图层工具使用的核心算法，避免批处理与面板产出不同口径。每个
//       图层独立生成结果，单层失败只写入报告，不中断整批；源文件始终只读，
//       处理结果写进单独的输出目录。
// 调用：BatchProcessDialog 创建并在后台线程执行；测试中可直接同步 run()。
// ============================================================================

#pragma once

#include "algo/qa/attributecheck.h"
#include "algo/qa/qualityscore.h"
#include "algo/qa/topologycheck.h"
#include "data/osm/osmdata.h"

#include <QMetaType>
#include <QObject>
#include <QString>
#include <QVector>

#include <limits>
#include <memory>
#include <atomic>

/** 一个待批处理的文件图层。snapshot 非空时优先使用工作区里的编辑/清洗结果。 */
struct BatchLayerInput
{
    QString layerId;
    QString displayName;
    QString sourcePath;
    std::shared_ptr<const osm::OsmData> snapshot;
    osm::qa::QualityOptions qualityOptions;
    bool hasUnsavedChanges = false;
};

/** 整批共用的一套处理参数。 */
struct BatchProcessOptions
{
    bool topology = true;
    bool attributes = true;
    bool quality = true;
    bool clean = false;
    bool writeProcessed = false;
    bool snapUnconfirmed = false;

    QString targetCrs;          ///< 空 = 不转换；否则为 core::crsCatalog() 的 authId
    QString outputDirectory;
    QString outputFormat = QStringLiteral("osmx"); ///< "osmx" | "json"
    QString reportPath;         ///< 批次汇总 CSV
};

/** 单个图层的结果，同时用于批次 CSV 与界面结果表。 */
struct BatchLayerResult
{
    QString layerId;
    QString displayName;
    QString sourcePath;
    bool ok = false;
    bool cancelled = false;
    bool usedSnapshot = false;
    QString error;

    qint64 nodes = 0;
    qint64 ways = 0;
    qint64 relations = 0;

    qint64 danglingEdges = 0;
    qint64 danglingConfirmed = 0;
    qint64 isolatedNodes = 0;
    qint64 duplicateGroups = 0;
    qint64 duplicateNodes = 0;
    qint64 attributeIssues = 0;

    bool qualityAvailable = false;
    bool qualityProvisional = false;
    double qualityTotal = std::numeric_limits<double>::quiet_NaN();
    double completeness = std::numeric_limits<double>::quiet_NaN();
    double accuracy = std::numeric_limits<double>::quiet_NaN();
    double consistency = std::numeric_limits<double>::quiet_NaN();
    double timeliness = std::numeric_limits<double>::quiet_NaN();

    bool cleaned = false;
    qint64 repairs = 0;
    qint64 skippedByPolicy = 0;
    bool cleanTruncated = false;

    bool transformed = false;
    QString targetCrs;
    qint64 clampedNodes = 0;
    QString outputPath;

    double elapsedMs = 0.0;
    qint64 peakMemoryBytes = -1;
};

/** 一次批处理的汇总结果。 */
struct BatchProcessResult
{
    QVector<BatchLayerResult> layers;
    QString reportPath;
    int succeeded = 0;
    int failed = 0;
    bool cancelled = false;
    QString error;
    double elapsedMs = 0.0;
};

Q_DECLARE_METATYPE(BatchLayerResult)
Q_DECLARE_METATYPE(std::shared_ptr<BatchProcessResult>)

class BatchProcessWorker : public QObject
{
    Q_OBJECT
public:
    explicit BatchProcessWorker(QObject *parent = nullptr);

    void setLayers(const QVector<BatchLayerInput> &layers) { m_layers = layers; }
    void setOptions(const BatchProcessOptions &options) { m_options = options; }

public slots:
    void run();
    void cancel() { m_cancel.store(true, std::memory_order_relaxed); }

signals:
    void progressChanged(int percent);
    void stageChanged(const QString &stage);
    void layerStarted(int index, const QString &displayName);
    void layerFinished(const BatchLayerResult &result);
    void finished(const std::shared_ptr<BatchProcessResult> &result);
    void failed(const QString &message);

private:
    BatchLayerResult processLayer(const BatchLayerInput &input, int index);
    bool writeProcessedLayer(const BatchLayerInput &input,
                             const std::shared_ptr<const osm::OsmData> &data,
                             int index, BatchLayerResult *result);
    bool writeReport(const std::shared_ptr<BatchProcessResult> &result) const;

    QVector<BatchLayerInput> m_layers;
    BatchProcessOptions m_options;
    std::atomic_bool m_cancel{false};
};
