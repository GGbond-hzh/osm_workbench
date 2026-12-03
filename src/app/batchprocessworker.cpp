// ============================================================================
// batchprocessworker.cpp —— 多图层批处理实现
// 所属：src/app（osm_workbench 可执行目标）
//
// 批处理按文件顺序执行，不把多个大文件同时展开到内存。每个图层的输出文件
// 使用独立名称，CSV 报告记录成功、失败、质量指标、清洗量、输出路径和耗时。
// ============================================================================

#include "batchprocessworker.h"

#include "algo/cleaner/attributeclean.h"
#include "algo/cleaner/topologyclean.h"
#include "data/geometry/CrsCatalog.h"
#include "io/datacache.h"
#include "io/format/osmbinarywriter.h"
#include "io/format/osmjsonexporter.h"

#include <QDateTime>
#include <QDir>
#include <QElapsedTimer>
#include <QFileInfo>
#include <QSaveFile>

#include <algorithm>
#include <cstddef>
#include <cmath>
#include <exception>

#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <psapi.h>
#endif

namespace {

constexpr int kCleanIssueLimit = 200000;

qint64 currentWorkingSetBytes()
{
#ifdef Q_OS_WIN
    PROCESS_MEMORY_COUNTERS counters{};
    if (GetProcessMemoryInfo(GetCurrentProcess(), &counters, sizeof(counters)))
        return static_cast<qint64>(counters.WorkingSetSize);
#endif
    return -1;
}

qint64 peakWorkingSetBytes()
{
#ifdef Q_OS_WIN
    PROCESS_MEMORY_COUNTERS counters{};
    if (GetProcessMemoryInfo(GetCurrentProcess(), &counters, sizeof(counters)))
        return static_cast<qint64>(counters.PeakWorkingSetSize);
#endif
    return -1;
}

int scaledProgress(double ratio, int begin, int end)
{
    ratio = std::clamp(ratio, 0.0, 1.0);
    return begin + int((end - begin) * ratio);
}

QString csvField(QString value)
{
    value.replace(QLatin1Char('"'), QStringLiteral("\"\""));
    return QLatin1Char('"') + value + QLatin1Char('"');
}

QString numberOrBlank(double value, int precision)
{
    return std::isfinite(value) ? QString::number(value, 'f', precision) : QString();
}

QString resultStatus(const BatchLayerResult &result)
{
    if (result.cancelled)
        return BatchProcessWorker::tr("已取消");
    return result.ok ? BatchProcessWorker::tr("成功") : BatchProcessWorker::tr("失败");
}

QString makeUniqueOutputPath(const QString &directory, const QString &sourcePath,
                             const QString &format, int index)
{
    const QString stem = QStringLiteral("%1_processed_%2")
                             .arg(QFileInfo(sourcePath).completeBaseName())
                             .arg(index + 1);
    QString candidate = QDir(directory).filePath(stem + QLatin1Char('.') + format);
    int suffix = 2;
    while (QFileInfo(candidate).exists()) {
        candidate = QDir(directory).filePath(
            QStringLiteral("%1_%2.%3").arg(stem).arg(suffix++).arg(format));
    }
    return QFileInfo(candidate).absoluteFilePath();
}

void recomputeExtent(osm::OsmData &data)
{
    data.bounds = {};
    data.nodeExtent = {};
    for (const auto &node : std::as_const(data.nodes)) {
        auto &b = data.nodeExtent;
        if (!b.valid) {
            b = {true, node.lat, node.lon, node.lat, node.lon};
            continue;
        }
        b.minLat = std::min(b.minLat, node.lat);
        b.minLon = std::min(b.minLon, node.lon);
        b.maxLat = std::max(b.maxLat, node.lat);
        b.maxLon = std::max(b.maxLon, node.lon);
    }
    data.bounds = data.nodeExtent;
}

} // namespace

BatchProcessWorker::BatchProcessWorker(QObject *parent)
    : QObject(parent)
{
    qRegisterMetaType<BatchLayerResult>();
    qRegisterMetaType<std::shared_ptr<BatchProcessResult>>();
}

void BatchProcessWorker::run()
{
    QElapsedTimer totalTimer;
    totalTimer.start();

    auto result = std::make_shared<BatchProcessResult>();
    result->reportPath = m_options.reportPath;

    if (m_layers.isEmpty()) {
        emit failed(tr("没有选择要处理的图层。"));
        return;
    }
    if (m_options.reportPath.trimmed().isEmpty()) {
        emit failed(tr("请指定批次报告的输出文件。"));
        return;
    }
    if (m_options.writeProcessed) {
        if (m_options.outputDirectory.trimmed().isEmpty()) {
            emit failed(tr("请指定处理后图层的输出目录。"));
            return;
        }
        QDir outputDir(m_options.outputDirectory);
        if (!outputDir.exists() && !QDir().mkpath(outputDir.absolutePath())) {
            emit failed(tr("无法创建输出目录：%1").arg(outputDir.absolutePath()));
            return;
        }
    }

    try {
        result->layers.reserve(m_layers.size());
        for (int index = 0; index < m_layers.size(); ++index) {
            if (m_cancel.load()) {
                result->cancelled = true;
                break;
            }

            emit layerStarted(index, m_layers.at(index).displayName);
            emit stageChanged(tr("正在处理 %1 / %2：%3")
                                  .arg(index + 1)
                                  .arg(m_layers.size())
                                  .arg(m_layers.at(index).displayName));
            BatchLayerResult layerResult = processLayer(m_layers.at(index), index);
            if (!layerResult.ok && !layerResult.cancelled) {
                ++result->failed;
            } else if (layerResult.ok) {
                ++result->succeeded;
            }
            if (m_options.writeProcessed && layerResult.ok && layerResult.outputPath.isEmpty()) {
                // processLayer 负责写文件；这里保留防御，避免成功行遗漏产物。
                layerResult.ok = false;
                layerResult.error = tr("未生成处理后图层文件。");
                --result->succeeded;
                ++result->failed;
            }
            if (layerResult.cancelled)
                result->cancelled = true;

            result->layers.append(layerResult);
            emit layerFinished(layerResult);
            emit progressChanged(int(100.0 * (index + 1) / m_layers.size()));

            if (layerResult.cancelled)
                break;
        }

        if (!writeReport(result)) {
            result->error = tr("批次报告写入失败：%1").arg(m_options.reportPath);
        }
        result->elapsedMs = totalTimer.elapsed();
        emit progressChanged(result->cancelled ? 0 : 100);
        emit finished(result);
    } catch (const std::exception &e) {
        emit failed(tr("批处理失败：%1").arg(QString::fromUtf8(e.what())));
    }
}

BatchLayerResult BatchProcessWorker::processLayer(const BatchLayerInput &input, int index)
{
    QElapsedTimer timer;
    timer.start();
    BatchLayerResult result;
    result.layerId = input.layerId;
    result.displayName = input.displayName;
    result.sourcePath = input.sourcePath;
    result.usedSnapshot = input.snapshot != nullptr;

    const qint64 baseline = currentWorkingSetBytes();
    auto progress = [this, index](double ratio) {
        const double layerRatio = (index + std::clamp(ratio, 0.0, 1.0))
                                 / std::max<qsizetype>(1, m_layers.size());
        emit progressChanged(int(100.0 * layerRatio));
    };

    if (m_cancel.load()) {
        result.cancelled = true;
        result.error = tr("批处理已取消");
        return result;
    }

    QString error;
    std::shared_ptr<const osm::OsmData> source = input.snapshot;
    if (!source) {
        source = osm::io::loadAnalysisData(
            input.sourcePath, &error,
            [&](double p) { progress(p * 0.30); }, &m_cancel,
            [this](const QString &phase) { emit stageChanged(phase); });
    }
    if (!source) {
        result.cancelled = m_cancel.load();
        result.error = result.cancelled ? tr("批处理已取消")
                                        : (error.isEmpty() ? tr("无法读取图层数据") : error);
        result.elapsedMs = timer.elapsed();
        return result;
    }

    const bool needsTopology = m_options.topology || m_options.clean || m_options.quality;
    const bool needsAttributes = m_options.attributes || m_options.clean || m_options.quality;
    osm::qa::TopologyOptions topologyOptions;
    topologyOptions.maxIssuesPerType = m_options.clean ? kCleanIssueLimit : 0;
    osm::qa::AttributeOptions attributeOptions;
    attributeOptions.maxDetailsPerType = m_options.clean ? kCleanIssueLimit : 0;

    std::shared_ptr<osm::qa::TopologyReport> topology;
    std::shared_ptr<osm::qa::AttributeReport> attributes;
    std::shared_ptr<osm::OsmData> working;
    std::shared_ptr<const osm::OsmData> current = source;

    if (needsTopology) {
        emit stageChanged(tr("%1：拓扑检查").arg(input.displayName));
        topology = std::make_shared<osm::qa::TopologyReport>(
            osm::qa::checkTopology(*source, topologyOptions,
                                   [&](double p) { progress(0.30 + p * 0.12); }, &m_cancel));
        if (!topology->ok()) {
            result.cancelled = m_cancel.load();
            result.error = topology->error;
            result.elapsedMs = timer.elapsed();
            return result;
        }
    }

    if (needsAttributes) {
        emit stageChanged(tr("%1：道路属性检查").arg(input.displayName));
        attributes = std::make_shared<osm::qa::AttributeReport>(
            osm::qa::checkAttributes(*source, attributeOptions,
                                     [&](double p) { progress(0.42 + p * 0.08); }, &m_cancel));
        if (!attributes->ok()) {
            result.cancelled = m_cancel.load();
            result.error = attributes->error;
            result.elapsedMs = timer.elapsed();
            return result;
        }
    }

    if (m_options.clean) {
        emit stageChanged(tr("%1：自动清洗").arg(input.displayName));
        osm::cleaner::CleanOptions cleanOptions;
        cleanOptions.snapUnconfirmed = m_options.snapUnconfirmed;
        cleanOptions.snapToleranceMeters = topologyOptions.danglingNearbyMeters;
        cleanOptions.joinVertexMeters = topologyOptions.duplicateToleranceMeters;
        osm::cleaner::CleanResult cleaned = osm::cleaner::cleanTopology(
            *source, *topology, cleanOptions,
            [&](double p) { progress(0.50 + p * 0.15); }, &m_cancel);
        if (!cleaned.report.ok() || !cleaned.data) {
            result.cancelled = m_cancel.load();
            result.error = cleaned.report.error;
            result.elapsedMs = timer.elapsed();
            return result;
        }
        working = std::move(cleaned.data);
        result.cleaned = true;
        result.repairs = cleaned.report.totalRepairs();
        result.skippedByPolicy = cleaned.report.totalSkipped();
        result.cleanTruncated = cleaned.report.truncated;

        emit stageChanged(tr("%1：道路属性清洗").arg(input.displayName));
        osm::qa::AttributeOptions cleanAttributeOptions;
        cleanAttributeOptions.maxDetailsPerType = kCleanIssueLimit;
        auto beforeAttributes = osm::qa::checkAttributes(
            *working, cleanAttributeOptions,
            [&](double p) { progress(0.65 + p * 0.05); }, &m_cancel);
        if (!beforeAttributes.ok()) {
            result.cancelled = m_cancel.load();
            result.error = beforeAttributes.error;
            result.elapsedMs = timer.elapsed();
            return result;
        }
        const auto attributeClean = osm::cleaner::cleanAttributesInPlace(
            *working, beforeAttributes, {},
            [&](double p) { progress(0.70 + p * 0.05); }, &m_cancel);
        if (!attributeClean.ok()) {
            result.cancelled = m_cancel.load();
            result.error = attributeClean.error;
            result.elapsedMs = timer.elapsed();
            return result;
        }
        result.repairs += attributeClean.promotedMultilingualNames
                          + attributeClean.normalizedOnewayTags
                          + attributeClean.roundaboutOnewayFixed
                          + attributeClean.motorwayOnewayFixed;

        emit stageChanged(tr("%1：复检清洗结果").arg(input.displayName));
        topology = std::make_shared<osm::qa::TopologyReport>(
            osm::qa::checkTopology(*working, topologyOptions,
                                   [&](double p) { progress(0.75 + p * 0.05); }, &m_cancel));
        if (!topology->ok()) {
            result.cancelled = m_cancel.load();
            result.error = topology->error;
            result.elapsedMs = timer.elapsed();
            return result;
        }
        attributes = std::make_shared<osm::qa::AttributeReport>(
            osm::qa::checkAttributes(*working, attributeOptions,
                                     [&](double p) { progress(0.80 + p * 0.05); }, &m_cancel));
        if (!attributes->ok()) {
            result.cancelled = m_cancel.load();
            result.error = attributes->error;
            result.elapsedMs = timer.elapsed();
            return result;
        }
        current = working;
    }


    if (topology) {
        result.danglingEdges = topology->danglingCount;
        result.danglingConfirmed = topology->danglingConfirmedCount;
        result.isolatedNodes = topology->isolatedCount;
        result.duplicateGroups = topology->duplicateGroupCount;
        result.duplicateNodes = topology->duplicateNodeCount;
    }
    if (attributes) {
        result.attributeIssues = attributes->counts[0] + attributes->counts[1] + attributes->counts[2];
    }

    if (m_options.quality) {
        emit stageChanged(tr("%1：四维质量评分").arg(input.displayName));
        auto qualityOptions = input.qualityOptions;
        qualityOptions.evaluatedAt = QDateTime::currentDateTimeUtc();
        const auto quality = osm::qa::scoreQuality(
            *current, topology ? *topology : osm::qa::TopologyReport{},
            attributes ? *attributes : osm::qa::AttributeReport{},
            qualityOptions, &m_cancel,
            [&](double p) { progress(0.85 + p * 0.05); });
        if (!quality.ok()) {
            result.cancelled = m_cancel.load();
            result.error = quality.error;
            result.elapsedMs = timer.elapsed();
            return result;
        }
        result.qualityAvailable = true;
        result.qualityProvisional = quality.provisional();
        result.qualityTotal = quality.total;
        const auto dimensionScore = [&quality](int dimension) {
            const auto &value = quality.dimensions[static_cast<std::size_t>(dimension)];
            return value.available ? value.score : std::numeric_limits<double>::quiet_NaN();
        };
        result.completeness = dimensionScore(0);
        result.accuracy = dimensionScore(1);
        result.consistency = dimensionScore(2);
        result.timeliness = dimensionScore(3);
    }

    if (!m_options.targetCrs.isEmpty()) {
        const auto *crs = core::findCrs(m_options.targetCrs);
        if (!crs) {
            result.error = tr("未知目标坐标系：%1").arg(m_options.targetCrs);
            result.elapsedMs = timer.elapsed();
            return result;
        }
        emit stageChanged(tr("%1：转换到 %2").arg(input.displayName, crs->name));
        qint64 clamped = 0;
        qint64 completed = 0;
        auto transformed = std::make_shared<osm::OsmData>(*current);
        const qint64 total = qint64(transformed->nodes.size());
        for (auto &node : transformed->nodes) {
            if (m_cancel.load()) {
                result.cancelled = true;
                result.error = tr("批处理已取消");
                result.elapsedMs = timer.elapsed();
                return result;
            }
            core::CrsPoint point;
            bool wasClamped = false;
            if (!core::toCrs(*crs, {node.lon, node.lat}, &point, &wasClamped)) {
                result.error = tr("节点 %1 坐标转换失败。").arg(node.id);
                result.elapsedMs = timer.elapsed();
                return result;
            }
            node.lon = point.x;
            node.lat = point.y;
            clamped += wasClamped ? 1 : 0;
            if ((++completed % 50000) == 0)
                progress(0.90 + 0.05 * double(completed) / std::max<qint64>(1, total));
        }
        recomputeExtent(*transformed);
        current = transformed;
        result.transformed = true;
        result.targetCrs = crs->authId;
        result.clampedNodes = clamped;
    }

    result.nodes = qint64(current->nodes.size());
    result.ways = qint64(current->ways.size());
    result.relations = qint64(current->relations.size());

    if (m_options.writeProcessed) {
        emit stageChanged(tr("%1：写出处理结果").arg(input.displayName));
        if (!writeProcessedLayer(input, current, index, &result)) {
            result.elapsedMs = timer.elapsed();
            return result;
        }
    }

    const qint64 peak = peakWorkingSetBytes();
    result.peakMemoryBytes = baseline >= 0 && peak >= 0
                                 ? qMax<qint64>(0, peak - baseline)
                                 : -1;
    result.ok = true;
    result.elapsedMs = timer.elapsed();
    progress(1.0);
    return result;
}

bool BatchProcessWorker::writeProcessedLayer(
    const BatchLayerInput &input, const std::shared_ptr<const osm::OsmData> &data,
    int index, BatchLayerResult *result)
{
    QString format = m_options.outputFormat.trimmed().toLower();
    if (format != QLatin1String("osmx") && format != QLatin1String("json")) {
        result->error = tr("不支持的输出格式：%1").arg(format);
        return false;
    }

    const QDir directory(m_options.outputDirectory);
    const QString outputPath = makeUniqueOutputPath(
        directory.absolutePath(), input.sourcePath, format, index);
    QSaveFile file(outputPath);
    if (!file.open(QIODevice::WriteOnly)) {
        result->error = tr("无法写入输出文件：%1（%2）")
                            .arg(outputPath, file.errorString());
        return false;
    }

    QString error;
    bool ok = false;
    if (format == QLatin1String("osmx")) {
        osm::io::OsmBinaryWriter writer;
        ok = writer.write(file, *data, &error);
    } else {
        osm::io::OsmJsonExporter writer;
        ok = writer.write(file, *data, &error, {}, &m_cancel);
    }
    if (!ok || m_cancel.load()) {
        result->cancelled = m_cancel.load();
        result->error = result->cancelled ? tr("批处理已取消")
                                          : tr("写出处理结果失败：%1").arg(error);
        return false;
    }
    if (!file.commit()) {
        result->error = tr("保存处理结果失败：%1（%2）")
                            .arg(outputPath, file.errorString());
        return false;
    }
    result->outputPath = outputPath;
    return true;
}

bool BatchProcessWorker::writeReport(
    const std::shared_ptr<BatchProcessResult> &result) const
{
    const QFileInfo reportInfo(m_options.reportPath);
    QDir reportDir = reportInfo.absoluteDir();
    if (!reportDir.exists() && !QDir().mkpath(reportDir.absolutePath()))
        return false;

    QSaveFile file(reportInfo.absoluteFilePath());
    if (!file.open(QIODevice::WriteOnly))
        return false;

    const QStringList header = {
        tr("图层"), tr("源文件"), tr("状态"), tr("使用工作区结果"),
        tr("节点数"), tr("路径数"), tr("关系数"),
        tr("悬挂边"), tr("确认断链"), tr("孤立节点"), tr("重复节点组"), tr("重复节点"),
        tr("道路属性问题"), tr("质量总分"), tr("完整性"), tr("准确性"), tr("一致性"), tr("时效性"),
        tr("质量暂定"), tr("已清洗"), tr("修复数"), tr("策略跳过"), tr("明细截断"),
        tr("已转换"), tr("目标坐标系"), tr("纬度截断节点"),
        tr("输出文件"), tr("耗时(ms)"), tr("内存增量(MB)"), tr("说明")
    };
    QByteArray bytes("\xEF\xBB\xBF", 3);
    QStringList headerFields;
    headerFields.reserve(header.size());
    for (const QString &field : header)
        headerFields.append(csvField(field));
    bytes += headerFields.join(QLatin1Char(',')).toUtf8();
    bytes += '\n';
    if (file.write(bytes) != bytes.size())
        return false;

    for (const BatchLayerResult &layer : std::as_const(result->layers)) {
        const QStringList fields = {
            layer.displayName,
            layer.sourcePath,
            resultStatus(layer),
            layer.usedSnapshot ? tr("是") : tr("否"),
            QString::number(layer.nodes),
            QString::number(layer.ways),
            QString::number(layer.relations),
            QString::number(layer.danglingEdges),
            QString::number(layer.danglingConfirmed),
            QString::number(layer.isolatedNodes),
            QString::number(layer.duplicateGroups),
            QString::number(layer.duplicateNodes),
            QString::number(layer.attributeIssues),
            numberOrBlank(layer.qualityTotal, 2),
            numberOrBlank(layer.completeness, 2),
            numberOrBlank(layer.accuracy, 2),
            numberOrBlank(layer.consistency, 2),
            numberOrBlank(layer.timeliness, 2),
            layer.qualityProvisional ? tr("是") : tr("否"),
            layer.cleaned ? tr("是") : tr("否"),
            QString::number(layer.repairs),
            QString::number(layer.skippedByPolicy),
            layer.cleanTruncated ? tr("是") : tr("否"),
            layer.transformed ? tr("是") : tr("否"),
            layer.targetCrs,
            QString::number(layer.clampedNodes),
            layer.outputPath,
            QString::number(layer.elapsedMs, 'f', 0),
            layer.peakMemoryBytes >= 0
                ? QString::number(layer.peakMemoryBytes / 1048576.0, 'f', 2)
                : QString(),
            layer.error
        };
        QStringList escaped;
        escaped.reserve(fields.size());
        for (const QString &field : fields)
            escaped.append(csvField(field));
        bytes = escaped.join(QLatin1Char(',')).toUtf8();
        bytes += '\n';
        if (file.write(bytes) != bytes.size())
            return false;
    }

    return file.commit();
}
