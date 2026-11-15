// ============================================================================
// coordconvertworker.cpp —— 整层坐标转换的实现
//
// 流程：取数据（快照优先，否则解析源文件）→ 按 id 排序 → 逐节点转换并写
// CSV（同一遍顺便采样显示点）→ 汇总偏移/截断 → 抽样路径几何 → 建显示场景
// → overlayReady → finished。输出列与 osm_cli --input 完全一致；同一个源文件
// （文件名相同）两条路径得到的 CSV 逐字节相同；叠加层只是显示快照，
// 不写任何文件、不改源数据。
// ============================================================================

#include "coordconvertworker.h"

#include "data/geometry/CoordinateTransform.h"
#include "io/format/osmbinaryreader.h"
#include "io/parser/osmparser.h"

#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QPainterPath>
#include <QPointF>
#include <QSaveFile>
#include <QVector>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <limits>

#ifdef Q_OS_WIN
#include <windows.h> // 必须先于 psapi.h（后者依赖 WINAPI/BOOL 定义）
#include <psapi.h>
#endif

using core::CoordinateTransform;
using core::GeoDatum;
using core::LonLat;

namespace {

// 进程历史峰值工作集（字节），取不到返回 -1；与解析/清洗/拓扑检验同一口径
qint64 peakWorkingSetBytes()
{
#ifdef Q_OS_WIN
    PROCESS_MEMORY_COUNTERS pmc{};
    if (GetProcessMemoryInfo(GetCurrentProcess(), &pmc, sizeof(pmc)))
        return static_cast<qint64>(pmc.PeakWorkingSetSize);
#endif
    return -1;
}

// 与 osm_cli 相同的表头；两处口径一旦分叉，用户拿 GUI 和 CLI 的结果对不上
QByteArray headerFor(CoordConvertWorker::Mode mode)
{
    const QString header = mode == CoordConvertWorker::Mode::Mercator
                               ? QStringLiteral("文件,序号,节点ID,原经度,原纬度,输出E,输出N,备注")
                               : QStringLiteral("文件,序号,节点ID,原经度,原纬度,新经度,新纬度,偏移(m)");
    QByteArray payload("\xEF\xBB\xBF", 3);   // UTF-8 BOM，Excel 打开中文不乱码
    payload += header.toUtf8();
    payload += '\n';
    return payload;
}

// 显示快照的上限：省份级文件上千万节点，整份复制进画布既慢又吃内存。
// 抽样按固定步长（可复现），完整数值始终以 CSV 为准。
constexpr qint64 kMaxDisplayPoints = 120000;
constexpr qint64 kMaxDisplayWays = 20000;

void includePoint(osm::Bounds &bounds, double lon, double lat)
{
    if (!bounds.valid) {
        bounds.valid = true;
        bounds.minLon = bounds.maxLon = lon;
        bounds.minLat = bounds.maxLat = lat;
        return;
    }
    bounds.minLon = (std::min)(bounds.minLon, lon);
    bounds.maxLon = (std::max)(bounds.maxLon, lon);
    bounds.minLat = (std::min)(bounds.minLat, lat);
    bounds.maxLat = (std::max)(bounds.maxLat, lat);
}

void includeRect(osm::Bounds &bounds, const QRectF &rect)
{
    if (!rect.isValid())
        return;
    includePoint(bounds, rect.left(), rect.top());
    includePoint(bounds, rect.right(), rect.bottom());
}

} // namespace

CoordConvertWorker::CoordConvertWorker(QObject *parent)
    : QObject(parent)
{
}

void CoordConvertWorker::setSourceFile(const QString &path)
{
    m_sourcePath = path;
}

void CoordConvertWorker::setSnapshot(const std::shared_ptr<const osm::OsmData> &data)
{
    m_snapshot = data;
}

void CoordConvertWorker::setMode(Mode mode)
{
    m_mode = mode;
}

void CoordConvertWorker::setDatums(int from, int to)
{
    m_fromDatum = from;
    m_toDatum = to;
}

void CoordConvertWorker::setOutputFile(const QString &path)
{
    m_outputPath = path;
}

void CoordConvertWorker::cancel()
{
    m_cancel.store(true);
}

void CoordConvertWorker::run()
{
    QElapsedTimer timer;
    timer.start();
    // 取消不算错误，但也要让调用方停掉线程；统一走 failed，由界面翻译成「已取消」
    const auto fail = [this](const QString &message) {
        emit failed(m_cancel.load() ? tr("转换已取消") : message);
    };

    if (m_outputPath.isEmpty()) {
        fail(tr("未指定输出文件"));
        return;
    }
    if (QFileInfo(m_outputPath).suffix().compare(QLatin1String("csv"), Qt::CaseInsensitive) != 0) {
        fail(tr("输出文件必须是 .csv"));
        return;
    }
    if (!m_snapshot) {
        if (m_sourcePath.isEmpty() || !QFileInfo::exists(m_sourcePath)) {
            fail(tr("源文件不存在：%1").arg(m_sourcePath));
            return;
        }
        const QFileInfo source(m_sourcePath);
        const QFileInfo output(m_outputPath);
        if (source.absoluteFilePath().compare(output.absoluteFilePath(), Qt::CaseInsensitive) == 0
            || (output.exists() && source.canonicalFilePath() == output.canonicalFilePath())) {
            fail(tr("不能覆盖源文件，请选择其他输出文件名。"));
            return;
        }
    }

    // 数据来源：快照优先（里面有用户在编辑器里改过的内容与自动清洗结果，
    // 回源文件重读就等于把那些改动丢了）；没有快照才解析源文件
    osm::OsmData parsed;
    const osm::OsmData *data = m_snapshot.get();
    if (!data) {
        emit progressChanged(2);
        QFile file(m_sourcePath);
        if (!file.open(QIODevice::ReadOnly)) {
            fail(tr("无法打开源文件 %1：%2").arg(m_sourcePath, file.errorString()));
            return;
        }
        QString error;
        bool read = false;
        if (QFileInfo(m_sourcePath).suffix().compare(QLatin1String("osmx"), Qt::CaseInsensitive) == 0) {
            osm::io::OsmBinaryReader reader;
            read = reader.read(file, parsed, &error);
        } else {
            auto parser = osm::OsmParser::createForPath(m_sourcePath);
            if (!parser) {
                fail(tr("不支持的源文件格式：%1").arg(m_sourcePath));
                return;
            }
            // 解析阶段占总进度的前 20%，与导出面板的口径一致
            const auto progress = [this](double p) {
                emit progressChanged(int(20.0 * std::clamp(p, 0.0, 1.0)));
            };
            read = parser->parse(file, parsed, &error, progress, &m_cancel);
        }
        if (!read) {
            fail(m_cancel.load() ? QString() : tr("读取 %1 失败：%2").arg(m_sourcePath, error));
            return;
        }
        if (m_cancel.load()) { fail({}); return; }
        data = &parsed;
    }
    emit progressChanged(20);

    // 排序保证多次运行得到逐字节相同的 CSV（QHash 遍历顺序不稳定）
    QVector<qint64> ids;
    ids.reserve(data->nodes.size());
    for (auto it = data->nodes.cbegin(); it != data->nodes.cend(); ++it)
        ids.append(it.key());
    std::sort(ids.begin(), ids.end());

    QSaveFile output(m_outputPath);
    if (!output.open(QIODevice::WriteOnly)) {
        fail(tr("无法写入输出文件：%1（若该文件正被其他程序打开，请关闭后重试）")
                 .arg(m_outputPath));
        return;
    }
    const QByteArray header = headerFor(m_mode);
    if (output.write(header) != header.size()) {
        fail(tr("写出 CSV 失败：%1").arg(m_outputPath));
        return;
    }

    const QByteArray fileName = QFileInfo(m_sourcePath).fileName().toUtf8();
    const qint64 total = ids.size();
    qint64 done = 0;
    qint64 clampedCount = 0;
    double minOffset = std::numeric_limits<double>::infinity();
    double maxOffset = 0.0;
    char line[512];
    int lastPercent = 20;

    // 画布显示快照：与 CSV 同一遍遍历顺便收集，不额外扫描全量节点。
    // 投影模式在画布上仍按经纬度绘制（画布没有 CRS 概念），位置与源图层
    // 重合——这不会误导，图层名与提示里写的是「EPSG:3857」，数值见 CSV。
    const auto mapPoint = [this](double lon, double lat) {
        if (m_mode == Mode::Mercator)
            return QPointF(lon, lat);
        const LonLat target = CoordinateTransform::convert(
            LonLat{ lon, lat }, static_cast<GeoDatum>(m_fromDatum), static_cast<GeoDatum>(m_toDatum));
        return QPointF(target.lon, target.lat);
    };
    const qint64 pointStride =
        total > kMaxDisplayPoints ? (total + kMaxDisplayPoints - 1) / kMaxDisplayPoints : 1;
    app::MapScene overlayScene;
    overlayScene.points.reserve(qMin(total, kMaxDisplayPoints));
    overlayScene.pointIds.reserve(qMin(total, kMaxDisplayPoints));
    osm::Bounds overlayBounds;

    for (qint64 id : ids) {
        if (m_cancel.load()) { fail({}); return; }
        const auto found = data->nodes.constFind(id);
        if (found == data->nodes.cend())
            continue;
        const osm::Node &node = found.value();
        const LonLat source{ node.lon, node.lat };
        ++done;

        int written = 0;
        if (m_mode == Mode::Mercator) {
            bool clamped = false;
            const core::WebMercatorPoint target = CoordinateTransform::toWebMercator(source, &clamped);
            if (clamped)
                ++clampedCount;
            written = std::snprintf(
                line, sizeof(line), "%s,%lld,%lld,%.8f,%.8f,%.4f,%.4f,%s\n",
                fileName.constData(), static_cast<long long>(done), static_cast<long long>(id),
                source.lon, source.lat, target.x, target.y,
                clamped ? "纬度超限，已截断到 ±85.05112878°" : "");
        } else {
            const LonLat target = CoordinateTransform::convert(
                source, static_cast<GeoDatum>(m_fromDatum), static_cast<GeoDatum>(m_toDatum));
            const double offset = CoordinateTransform::distanceMeters(source, target);
            minOffset = (std::min)(minOffset, offset);
            maxOffset = (std::max)(maxOffset, offset);
            written = std::snprintf(
                line, sizeof(line), "%s,%lld,%lld,%.8f,%.8f,%.8f,%.8f,%.3f\n",
                fileName.constData(), static_cast<long long>(done), static_cast<long long>(id),
                source.lon, source.lat, target.lon, target.lat, offset);
        }
        if (written <= 0 || output.write(line, written) != written) {
            fail(tr("写出 CSV 失败：%1").arg(m_outputPath));
            return;
        }

        if (pointStride == 1 || ((done - 1) % pointStride) == 0) {
            const QPointF point = mapPoint(node.lon, node.lat);
            overlayScene.points.append(point);
            overlayScene.pointIds.append(id);
            includePoint(overlayBounds, point.x(), point.y());
        }

        // 每 0.5% 或每 5 万节点报一次进度——跨线程信号也要有节制
        const int percent = total > 0 ? 20 + int(75.0 * double(done) / double(total)) : 95;
        if (percent != lastPercent && (done % 50000 == 0 || percent > lastPercent)) {
            lastPercent = percent;
            emit progressChanged(percent);
        }
    }

    if (!output.commit()) {
        fail(tr("写出 CSV 失败：%1").arg(m_outputPath));
        return;
    }
    emit progressChanged(96);

    // 路径几何：道路/水系等按 id 等步长抽样，保证取到空间上分散的样本；
    // 每个顶点都套用同一变换，因此叠加层与 CSV 里的节点坐标一致。
    const qint64 wayTotal = data->ways.size();
    const qint64 wayStride =
        wayTotal > kMaxDisplayWays ? (wayTotal + kMaxDisplayWays - 1) / kMaxDisplayWays : 1;
    if (wayTotal > 0 && !m_cancel.load()) {
        QVector<qint64> wayIds;
        wayIds.reserve(wayTotal);
        for (auto it = data->ways.cbegin(); it != data->ways.cend(); ++it)
            wayIds.append(it.key());
        std::sort(wayIds.begin(), wayIds.end());
        overlayScene.features.reserve(qMin(wayTotal, kMaxDisplayWays));
        qint64 sampledWays = 0;
        for (qint64 index = 0; index < wayIds.size(); index += wayStride) {
            if ((sampledWays++ & 4095) == 0 && m_cancel.load()) { fail({}); return; }
            const auto wayIt = data->ways.constFind(wayIds.at(index));
            if (wayIt == data->ways.cend())
                continue;
            const osm::Way &way = wayIt.value();
            QPainterPath path;
            bool started = false;
            for (qint64 ref : way.nodeIds) {
                const auto nodeIt = data->nodes.constFind(ref);
                if (nodeIt == data->nodes.cend()) {
                    started = false;   // 缺引用就断开，不臆造连接
                    continue;
                }
                const QPointF point = mapPoint(nodeIt->lon, nodeIt->lat);
                if (!started) {
                    path.moveTo(point);
                    started = true;
                } else {
                    path.lineTo(point);
                }
            }
            if (path.elementCount() < 2)
                continue;
            app::MapFeature feature;
            feature.id = way.id;
            feature.tags = way.tags;
            feature.referenceCount = way.nodeIds.size();
            feature.path = path;
            feature.bounds = path.boundingRect();
            feature.style = app::styleForTags(way.tags);
            feature.layer = 1;
            includeRect(overlayBounds, feature.bounds);
            overlayScene.features.append(std::move(feature));
        }
    }

    if (overlayScene.points.isEmpty() && overlayScene.features.isEmpty()) {
        emit progressChanged(100);
    } else {
        overlayScene.bounds = overlayBounds;
        if (app::prepareMapScene(overlayScene)) {
            QString targetText;
            if (m_mode == Mode::Mercator)
                targetText = QStringLiteral("EPSG:3857");
            else
                targetText = CoordinateTransform::datumName(static_cast<GeoDatum>(m_toDatum));

            app::CoordOverlay overlay;
            overlay.name = tr("%1 → %2（转换结果）")
                               .arg(QFileInfo(m_sourcePath).fileName(), targetText);
            overlay.crsText = targetText;
            overlay.nodeCount = done;
            overlay.shownPoints = overlayScene.points.size();
            overlay.shownWays = overlayScene.features.size();
            overlay.sampled = pointStride > 1 || wayStride > 1;
            overlay.details = tr("整层坐标转换的只读显示快照；完整点表：%1").arg(m_outputPath);
            if (m_mode == Mode::Mercator)
                overlay.details += tr("\nWeb 墨卡托只改变数值表示，画布按经纬度绘制，"
                                      "因此与源图层位置重合；米制坐标见 CSV。");
            if (overlay.sampled)
                overlay.details += tr("\n显示为抽样：节点 %1 / %2、路径 %3 / %4；全量数值见 CSV。")
                                       .arg(overlay.shownPoints)
                                       .arg(done)
                                       .arg(overlay.shownWays)
                                       .arg(wayTotal);
            overlay.scene = std::make_shared<const app::MapScene>(std::move(overlayScene));
            emit overlayReady(overlay);
        }
        emit progressChanged(100);
    }
    if (minOffset > maxOffset) {   // 没有任何节点时 min 还停在 inf
        minOffset = 0.0;
        maxOffset = 0.0;
    }
    emit finished(m_outputPath, done, double(timer.elapsed()), minOffset, maxOffset, clampedCount,
                  peakWorkingSetBytes());
}
