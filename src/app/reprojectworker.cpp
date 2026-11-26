// ============================================================================
// reprojectworker.cpp —— 整层重投影的实现
//
// 流程：取数据（工作区快照 → 最近一次解析缓存 → 重新解析）→ 逐节点换算到
// 目标坐标（3857 时为米制值）→ 复制路径/关系（QVector/QHash 写时复制，几乎
// 不额外占内存）→ 建完整显示场景（3857 用反算映射回经纬度）→ 一次性交回
// ReprojectResult。全程不写盘；导出由用户在图层列表里另行触发。
// ============================================================================

#include "reprojectworker.h"

#include "data/geometry/CoordinateTransform.h"
#include "io/datacache.h"
#include "io/format/osmbinaryreader.h"
#include "io/parser/osmparser.h"

#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QPointF>

#include <algorithm>
#include <cmath>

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

} // namespace

ReprojectWorker::ReprojectWorker(QObject *parent)
    : QObject(parent)
{
}

void ReprojectWorker::setSourceFile(const QString &path)
{
    m_sourcePath = path;
}

void ReprojectWorker::setSnapshot(const std::shared_ptr<const osm::OsmData> &data)
{
    m_snapshot = data;
}

void ReprojectWorker::setMode(Mode mode)
{
    m_mode = mode;
}

void ReprojectWorker::setDatums(int from, int to)
{
    m_fromDatum = from;
    m_toDatum = to;
}

void ReprojectWorker::cancel()
{
    m_cancel.store(true);
}

void ReprojectWorker::run()
{
    QElapsedTimer timer;
    timer.start();
    const auto fail = [this](const QString &message) {
        emit failed(m_cancel.load() ? tr("重投影已取消") : message);
    };

    // ---- 取数据：工作区快照 > 最近一次解析缓存 > 重新解析 ------------------
    std::shared_ptr<const osm::OsmData> source;
    if (m_snapshot && !m_snapshot->summaryOnly) {
        source = m_snapshot;
        emit progressChanged(20);
    } else {
        source = osm::io::cachedParsedData(m_sourcePath);
        if (source)
            emit progressChanged(20);
    }
    if (!source) {
        if (m_sourcePath.isEmpty() || !QFileInfo::exists(m_sourcePath)) {
            fail(tr("源文件不存在：%1").arg(m_sourcePath));
            return;
        }
        QFile file(m_sourcePath);
        if (!file.open(QIODevice::ReadOnly)) {
            fail(tr("无法打开源文件 %1：%2").arg(m_sourcePath, file.errorString()));
            return;
        }
        auto parsed = std::make_shared<osm::OsmData>();
        QString error;
        bool read = false;
        if (QFileInfo(m_sourcePath).suffix().compare(QLatin1String("osmx"), Qt::CaseInsensitive) == 0) {
            osm::io::OsmBinaryReader reader;
            read = reader.read(file, *parsed, &error, [this](double p) {
                emit progressChanged(int(20.0 * std::clamp(p, 0.0, 1.0)));
            }, &m_cancel);
        } else {
            auto parser = osm::OsmParser::createForPath(m_sourcePath);
            if (!parser) {
                fail(tr("不支持的源文件格式：%1").arg(m_sourcePath));
                return;
            }
            read = parser->parse(file, *parsed, &error,
                                 [this](double p) {
                                     emit progressChanged(int(20.0 * std::clamp(p, 0.0, 1.0)));
                                 },
                                 &m_cancel);
        }
        if (!read) {
            fail(m_cancel.load() ? QString() : tr("读取 %1 失败：%2").arg(m_sourcePath, error));
            return;
        }
        // 留一份给后续检查/再次重投影复用，避免动辄重读上千万节点
        osm::io::retainParsedData(m_sourcePath, parsed);
        source = std::move(parsed);
    }
    if (m_cancel.load()) { fail({}); return; }
    if (source->nodes.isEmpty()) {
        fail(tr("图层没有节点数据，无法重投影。"));
        return;
    }

    // ---- 逐节点换算：目标坐标直接存进 OsmData ------------------------------
    // 基准面转换后的经纬度仍是「度」，显示与导出一致；EPSG:3857 存的是米制
    // 值，显示时再由反算映射回经纬度（见下面的 scene 构建）。
    auto converted = std::make_shared<osm::OsmData>();
    converted->summaryOnly = false;
    converted->sourceFile = m_sourcePath;
    converted->nodes.reserve(source->nodes.size());
    // 路径/关系只带引用与标签，写时复制即可共享，不必逐条深拷贝
    converted->ways = source->ways;
    converted->relations = source->relations;

    qint64 done = 0;
    qint64 clamped = 0;
    const qint64 total = source->nodes.size();
    int lastPercent = 20;
    for (auto it = source->nodes.cbegin(); it != source->nodes.cend(); ++it) {
        if (m_cancel.load()) { fail({}); return; }
        osm::Node node = it.value();
        if (m_mode == Mode::Mercator) {
            bool wasClamped = false;
            const core::WebMercatorPoint target =
                CoordinateTransform::toWebMercator(LonLat{ node.lon, node.lat }, &wasClamped);
            if (wasClamped)
                ++clamped;
            node.lon = target.x;
            node.lat = target.y;
        } else {
            const LonLat target = CoordinateTransform::convert(
                LonLat{ node.lon, node.lat }, static_cast<GeoDatum>(m_fromDatum),
                static_cast<GeoDatum>(m_toDatum));
            node.lon = target.lon;
            node.lat = target.lat;
        }
        converted->addNode(std::move(node));

        const int percent = 20 + int(45.0 * double(++done) / double(total));
        if (percent != lastPercent && (done % 50000 == 0 || percent > lastPercent)) {
            lastPercent = percent;
            emit progressChanged(percent);
        }
    }
    converted->finalizeBounds();

    // ---- 显示场景：完整数据，不抽样 ---------------------------------------
    // 画布只有经纬度概念：EPSG:3857 的米制值必须逐个反算回去；基准面结果
    // 本来就是经纬度，直通。
    const app::MapPointMapper mapPoint =
        m_mode == Mode::Mercator
            ? app::MapPointMapper([](double x, double y) {
                  const LonLat lonLat = CoordinateTransform::fromWebMercator({ x, y });
                  return QPointF(lonLat.lon, lonLat.lat);
              })
            : app::MapPointMapper();
    emit progressChanged(65);
    auto scene = app::buildMapScene(*converted, &m_cancel, [this](double p) {
        emit progressChanged(65 + int(33.0 * std::clamp(p, 0.0, 1.0)));
    }, 0, mapPoint);
    if (!scene) {
        fail(m_cancel.load() ? QString() : tr("构建显示场景失败。"));
        return;
    }

    app::ReprojectResult result;
    result.sourcePath = m_sourcePath;
    result.mode = int(m_mode);
    result.crsText = m_mode == Mode::Mercator
                         ? QStringLiteral("EPSG:3857")
                         : CoordinateTransform::datumName(static_cast<GeoDatum>(m_toDatum));
    result.nodeCount = qint64(converted->nodes.size());
    result.wayCount = qint64(converted->ways.size());
    result.relationCount = qint64(converted->relations.size());
    result.clampedCount = clamped;
    result.elapsedMs = double(timer.elapsed());
    result.peakMemoryBytes = peakWorkingSetBytes();
    result.scene = scene;
    result.data = converted;

    emit progressChanged(100);
    emit finished(result);
}
