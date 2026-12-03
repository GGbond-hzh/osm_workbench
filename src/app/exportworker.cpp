#include "exportworker.h"
#include "io/format/osmbinaryreader.h"
#include "io/format/osmbinarywriter.h"
#include "io/format/osmjsonexporter.h"
#include "io/format/navdata.h"
#include "io/format/navwriter.h"
#include "io/format/navdatabase.h"
#include "data/osm/osmdata.h"
#include "io/parser/osmparser.h"
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QSaveFile>
#include <QSet>
#include <algorithm>
#include <limits>
#include <stdexcept>

namespace {
using IdMap = QHash<qint64, qint64>;
qint64 mapped(const IdMap &map, qint64 id) { return map.value(id, id); }
bool sameTags(const QVector<osm::Tag> &a, const QVector<osm::Tag> &b)
{
    if (a.size() != b.size()) return false;
    QVector<QPair<QString, QString>> aa, bb;
    for (const auto &t : a) aa.append({t.key, t.value});
    for (const auto &t : b) bb.append({t.key, t.value});
    std::sort(aa.begin(), aa.end()); std::sort(bb.begin(), bb.end());
    return aa == bb;
}
void unite(osm::Bounds &a, const osm::Bounds &b)
{
    if (!b.valid) return;
    if (!a.valid) { a = b; return; }
    a.minLat = std::min(a.minLat, b.minLat); a.minLon = std::min(a.minLon, b.minLon);
    a.maxLat = std::max(a.maxLat, b.maxLat); a.maxLon = std::max(a.maxLon, b.maxLon);
}
bool merge(osm::OsmData &out, osm::OsmData &in, std::atomic_bool &cancel)
{
    IdMap nodeIds, wayIds, relationIds;
    QSet<qint64> reserved;
    // Generated IDs must not capture dangling negative references.
    const auto reserveRefs = [&reserved](const osm::OsmData &data) {
        for (const auto &w : data.ways)
            for (auto id : w.nodeIds) if (id < 0) reserved.insert(id);
        for (const auto &r : data.relations)
            for (const auto &m : r.members) if (m.ref < 0) reserved.insert(m.ref);
    };
    reserveRefs(out); reserveRefs(in);
    qint64 next = -1;
    const auto fresh = [&](const auto &existing, const auto &incoming) {
        while (existing.contains(next) || incoming.contains(next) || reserved.contains(next)) {
            if (next == std::numeric_limits<qint64>::min()) throw std::runtime_error("No free merge IDs");
            --next;
        }
        reserved.insert(next);
        return next;
    };
    for (auto &n : in.nodes) {
        if (cancel.load()) return false;
        const auto old = out.nodes.constFind(n.id);
        if (old != out.nodes.cend() && (old->lat != n.lat || old->lon != n.lon || !sameTags(old->tags, n.tags))) {
            const auto id = fresh(out.nodes, in.nodes); nodeIds.insert(n.id, id); n.id = id;
        }
    }
    for (auto &w : in.ways) {
        if (cancel.load()) return false;
        for (auto &id : w.nodeIds) id = mapped(nodeIds, id);
        const auto old = out.ways.constFind(w.id);
        if (old != out.ways.cend() && (old->nodeIds != w.nodeIds || !sameTags(old->tags, w.tags))) {
            const auto id = fresh(out.ways, in.ways); wayIds.insert(w.id, id); w.id = id;
        }
    }
    // Resolve forward/cyclic relation references before inserting any relations.
    QHash<qint64, QVector<qint64>> parents;
    QVector<qint64> changed;
    for (auto &r : in.relations) {
        if (cancel.load()) return false;
        for (auto &m : r.members) {
            if (m.type == osm::RelationMember::Type::Node) m.ref = mapped(nodeIds, m.ref);
            else if (m.type == osm::RelationMember::Type::Way) m.ref = mapped(wayIds, m.ref);
            else parents[m.ref].append(r.id);
        }
        const auto old = out.relations.constFind(r.id);
        if (old == out.relations.cend()) continue;
        bool equal = sameTags(old->tags, r.tags) && old->members.size() == r.members.size();
        for (qsizetype i = 0; equal && i < r.members.size(); ++i) {
            const auto &a = old->members[i]; const auto &b = r.members[i];
            equal = a.type == b.type && a.ref == b.ref && a.role == b.role;
        }
        if (!equal) { relationIds.insert(r.id, fresh(out.relations, in.relations)); changed.append(r.id); }
    }
    for (qsizetype i = 0; i < changed.size(); ++i) {
        if (cancel.load()) return false;
        for (auto parent : parents.value(changed[i])) {
            if (out.relations.contains(parent) && !relationIds.contains(parent)) {
                relationIds.insert(parent, fresh(out.relations, in.relations)); changed.append(parent);
            }
        }
    }
    for (auto &r : in.relations) {
        r.id = mapped(relationIds, r.id);
        for (auto &m : r.members)
            if (m.type == osm::RelationMember::Type::Relation) m.ref = mapped(relationIds, m.ref);
    }
    const auto append = [&cancel](auto &target, auto &source) {
        for (auto it = source.begin(); it != source.end();) {
            if (cancel.load()) return false;
            auto &element = it.value();
            if (!target.contains(element.id)) target.insert(element.id, std::move(element));
            else {
                // Identical geometry/tags were already deduplicated above. Keep
                // the latest known source metadata; unknown is the minimum sentinel.
                auto &kept = target[element.id];
                if (element.timestampMs > kept.timestampMs) kept.timestampMs = element.timestampMs;
            }
            it = source.erase(it);
        }
        return true;
    };
    if (!append(out.nodes, in.nodes) || !append(out.ways, in.ways) || !append(out.relations, in.relations)) return false;
    unite(out.bounds, in.bounds); unite(out.nodeExtent, in.nodeExtent);
    return true;
}
}

ExportWorker::ExportWorker(QObject *parent) : QObject(parent) {}
void ExportWorker::setSourceFile(const QString &path) { m_sourcePaths = {path}; }
void ExportWorker::setSourceFiles(const QStringList &paths) { m_sourcePaths = paths; }
void ExportWorker::setOutputFile(const QString &path) { m_outputPath = path; }
void ExportWorker::setPostgresTarget(const osm::nav::PostgresImportOptions &options)
{
    m_postgresTarget = true;
    m_postgresOptions = options;
    m_outputPath = QStringLiteral("postgresql://%1:%2/%3#%4")
                        .arg(options.host).arg(options.port).arg(options.database, options.schema);
}
void ExportWorker::cancel() { m_cancel.store(true, std::memory_order_relaxed); }
void ExportWorker::run()
{
    QElapsedTimer timer; timer.start();
    const auto fail = [this](const QString &message) {
        emit exportFailed(m_cancel.load() ? tr("导出已取消") : message);
    };
    if (m_cancel.load()) { fail({}); return; }
    if (m_sourcePaths.isEmpty()) { fail(tr("请先勾选左侧需要导出的文件图层。")); return; }
    const QString suffix = QFileInfo(m_outputPath).suffix().toLower();
    const bool sqliteTarget = suffix == QLatin1String("sqlite")
        || suffix == QLatin1String("sqlite3");
    if (!m_postgresTarget && suffix != QLatin1String("osmx") && suffix != QLatin1String("json")
        && suffix != QLatin1String("osmnav") && !sqliteTarget) {
        fail(tr("不支持的导出格式（支持 .osmx、.json、.osmnav、.sqlite 与 PostgreSQL）")); return;
    }
    const QFileInfo outputInfo(m_outputPath);
    for (const auto &path : m_sourcePaths) {
        if (m_postgresTarget)
            break;
        const QFileInfo inputInfo(path);
        if (inputInfo.absoluteFilePath().compare(outputInfo.absoluteFilePath(), Qt::CaseInsensitive) == 0 ||
            (outputInfo.exists() && inputInfo.canonicalFilePath() == outputInfo.canonicalFilePath())) {
            fail(tr("不能覆盖源文件，请选择其他导出文件名。")); return;
        }
    }
    try {
        osm::OsmData data;
        QString error;
        int fromWorkspace = 0;
        const bool navigationExport = suffix == QLatin1String("osmnav") || sqliteTarget || m_postgresTarget;
        const int readBudget = navigationExport ? 55 : 70;
        for (qsizetype i = 0; i < m_sourcePaths.size(); ++i) {
            if (m_cancel.load()) { fail({}); return; }
            const auto &path = m_sourcePaths[i];
            osm::OsmData incoming;
            if (const auto snapshot = m_snapshots.value(path)) {
                // 工作区快照优先：里面有用户在编辑器里改过的内容，也有自动清洗
                // 的结果。这一支走到文件读取就等于把清洗结果丢了
                (i == 0 ? data : incoming) = *snapshot;
                ++fromWorkspace;
            } else {
                QFile file(path);
                if (!file.open(QIODevice::ReadOnly)) { fail(tr("无法打开源文件 %1：%2").arg(path, file.errorString())); return; }
                auto &destination = i == 0 ? data : incoming;
                const auto progress = [this, i, readBudget](double p) {
                    emit progressChanged(int(readBudget * (i + std::clamp(p, 0.0, 1.0) * 0.9) / m_sourcePaths.size()));
                };
                bool read = false;
                if (QFileInfo(path).suffix().compare(QLatin1String("osmx"), Qt::CaseInsensitive) == 0) {
                    osm::io::OsmBinaryReader reader;
                    read = reader.read(file, destination, &error, progress, &m_cancel);
                } else {
                    auto parser = osm::OsmParser::createForPath(path);
                    if (!parser) { fail(tr("不支持的源文件格式：%1").arg(path)); return; }
                    read = parser->parse(file, destination, &error, progress, &m_cancel);
                }
                if (!read) { fail(tr("读取 %1 失败：%2").arg(path, error)); return; }
            }
            if (i && !merge(data, incoming, m_cancel)) { fail({}); return; }
            emit progressChanged(int(readBudget * (i + 1) / m_sourcePaths.size()));
        }
        data.sourceFile = m_sourcePaths.join(QLatin1Char('\n'));
        if (m_cancel.load()) { fail({}); return; }
        if (sqliteTarget || m_postgresTarget) {
            osm::nav::NavDataset navigation;
            osm::nav::NavBuildReport buildReport;
            if (!osm::nav::buildNavDataset(data, navigation, &buildReport, &error)) {
                fail(tr("导航数据规范化失败：%1").arg(error)); return;
            }
            if (m_cancel.load()) { fail({}); return; }
            emit progressChanged(60);
            bool written = false;
            if (m_postgresTarget) {
                written = osm::nav::importNavToPostgres(
                    navigation, m_postgresOptions, nullptr, &error,
                    [this](double p) { emit progressChanged(60 + int(std::clamp(p, 0.0, 1.0) * 39)); },
                    &m_cancel);
            } else {
                written = osm::nav::exportNavToSqlite(
                    navigation, m_outputPath, nullptr, &error,
                    [this](double p) { emit progressChanged(60 + int(std::clamp(p, 0.0, 1.0) * 39)); },
                    &m_cancel);
            }
            if (!written || m_cancel.load()) { fail(tr("数据库导出失败：%1").arg(error)); return; }
            emit progressChanged(100);
            emit exportFinished(m_outputPath, timer.elapsed(), qint64(data.nodes.size()),
                                qint64(data.ways.size()), qint64(data.relations.size()),
                                fromWorkspace);
            return;
        }
        QSaveFile output(m_outputPath);
        if (!output.open(QIODevice::WriteOnly)) {
            // 目标被占用是「导出后文件还是旧的」的头号原因：写入没有发生，
            // 磁盘上留着上一次的内容，用户只会觉得导出没生效
            fail(tr("无法写入输出文件：%1（若该文件正被其他程序打开，请关闭后重试，"
                    "或另存为新的文件名）").arg(output.errorString()));
            return;
        }
        bool written = false;
        if (suffix == QLatin1String("osmnav")) {
            osm::nav::NavDataset navigation;
            osm::nav::NavBuildReport report;
            if (!osm::nav::buildNavDataset(data, navigation, &report, &error)) {
                fail(tr("导航数据规范化失败：%1").arg(error)); return;
            }
            if (m_cancel.load()) { fail({}); return; }
            emit progressChanged(60);
            osm::nav::NavWriter writer;
            written = writer.write(output, navigation, &error, [this](double p) {
                emit progressChanged(60 + int(std::clamp(p, 0.0, 1.0) * 39));
            }, &m_cancel);
        } else if (suffix == QLatin1String("osmx")) {
            osm::io::OsmBinaryWriter writer;
            written = writer.write(output, data, &error);
        } else {
            osm::io::OsmJsonExporter writer;
            written = writer.write(output, data, &error, [this](double p) {
                emit progressChanged(70 + int(std::clamp(p, 0.0, 1.0) * 29));
            }, &m_cancel);
        }
        if (!written || m_cancel.load()) { fail(tr("写入失败：%1").arg(error)); return; }
        if (!output.commit()) {
            fail(tr("保存失败：%1（目标文件可能正被其他程序占用，覆盖未完成，"
                    "磁盘上仍是上一次的内容）").arg(output.errorString()));
            return;
        }
        emit progressChanged(100);
        emit exportFinished(m_outputPath, timer.elapsed(), qint64(data.nodes.size()),
                            qint64(data.ways.size()), qint64(data.relations.size()),
                            fromWorkspace);
    } catch (const std::exception &e) {
        fail(tr("导出失败（请检查可用内存与数据）：%1").arg(QString::fromUtf8(e.what())));
    }
}
#include "exportworker.h"
#include "data/geometry/CrsCatalog.h"
#include "io/datacache.h"
#include "io/format/osmbinaryreader.h"
#include "io/format/osmbinarywriter.h"
#include "io/format/osmjsonexporter.h"
#include "io/format/navdata.h"
#include "io/format/navwriter.h"
#include "data/osm/osmdata.h"
#include "io/parser/osmparser.h"
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QSaveFile>
#include <QSet>
#include <algorithm>
#include <limits>
#include <stdexcept>

namespace {
using IdMap = QHash<qint64, qint64>;
qint64 mapped(const IdMap &map, qint64 id) { return map.value(id, id); }
bool sameTags(const QVector<osm::Tag> &a, const QVector<osm::Tag> &b)
{
    if (a.size() != b.size()) return false;
    QVector<QPair<QString, QString>> aa, bb;
    for (const auto &t : a) aa.append({t.key, t.value});
    for (const auto &t : b) bb.append({t.key, t.value});
    std::sort(aa.begin(), aa.end()); std::sort(bb.begin(), bb.end());
    return aa == bb;
}
void unite(osm::Bounds &a, const osm::Bounds &b)
{
    if (!b.valid) return;
    if (!a.valid) { a = b; return; }
    a.minLat = std::min(a.minLat, b.minLat); a.minLon = std::min(a.minLon, b.minLon);
    a.maxLat = std::max(a.maxLat, b.maxLat); a.maxLon = std::max(a.maxLon, b.maxLon);
}
bool merge(osm::OsmData &out, osm::OsmData &in, std::atomic_bool &cancel)
{
    IdMap nodeIds, wayIds, relationIds;
    QSet<qint64> reserved;
    // Generated IDs must not capture dangling negative references.
    const auto reserveRefs = [&reserved](const osm::OsmData &data) {
        for (const auto &w : data.ways)
            for (auto id : w.nodeIds) if (id < 0) reserved.insert(id);
        for (const auto &r : data.relations)
            for (const auto &m : r.members) if (m.ref < 0) reserved.insert(m.ref);
    };
    reserveRefs(out); reserveRefs(in);
    qint64 next = -1;
    const auto fresh = [&](const auto &existing, const auto &incoming) {
        while (existing.contains(next) || incoming.contains(next) || reserved.contains(next)) {
            if (next == std::numeric_limits<qint64>::min()) throw std::runtime_error("No free merge IDs");
            --next;
        }
        reserved.insert(next);
        return next;
    };
    for (auto &n : in.nodes) {
        if (cancel.load()) return false;
        const auto old = out.nodes.constFind(n.id);
        if (old != out.nodes.cend() && (old->lat != n.lat || old->lon != n.lon || !sameTags(old->tags, n.tags))) {
            const auto id = fresh(out.nodes, in.nodes); nodeIds.insert(n.id, id); n.id = id;
        }
    }
    for (auto &w : in.ways) {
        if (cancel.load()) return false;
        for (auto &id : w.nodeIds) id = mapped(nodeIds, id);
        const auto old = out.ways.constFind(w.id);
        if (old != out.ways.cend() && (old->nodeIds != w.nodeIds || !sameTags(old->tags, w.tags))) {
            const auto id = fresh(out.ways, in.ways); wayIds.insert(w.id, id); w.id = id;
        }
    }
    // Resolve forward/cyclic relation references before inserting any relations.
    QHash<qint64, QVector<qint64>> parents;
    QVector<qint64> changed;
    for (auto &r : in.relations) {
        if (cancel.load()) return false;
        for (auto &m : r.members) {
            if (m.type == osm::RelationMember::Type::Node) m.ref = mapped(nodeIds, m.ref);
            else if (m.type == osm::RelationMember::Type::Way) m.ref = mapped(wayIds, m.ref);
            else parents[m.ref].append(r.id);
        }
        const auto old = out.relations.constFind(r.id);
        if (old == out.relations.cend()) continue;
        bool equal = sameTags(old->tags, r.tags) && old->members.size() == r.members.size();
        for (qsizetype i = 0; equal && i < r.members.size(); ++i) {
            const auto &a = old->members[i]; const auto &b = r.members[i];
            equal = a.type == b.type && a.ref == b.ref && a.role == b.role;
        }
        if (!equal) { relationIds.insert(r.id, fresh(out.relations, in.relations)); changed.append(r.id); }
    }
    for (qsizetype i = 0; i < changed.size(); ++i) {
        if (cancel.load()) return false;
        for (auto parent : parents.value(changed[i])) {
            if (out.relations.contains(parent) && !relationIds.contains(parent)) {
                relationIds.insert(parent, fresh(out.relations, in.relations)); changed.append(parent);
            }
        }
    }
    for (auto &r : in.relations) {
        r.id = mapped(relationIds, r.id);
        for (auto &m : r.members)
            if (m.type == osm::RelationMember::Type::Relation) m.ref = mapped(relationIds, m.ref);
    }
    const auto append = [&cancel](auto &target, auto &source) {
        for (auto it = source.begin(); it != source.end();) {
            if (cancel.load()) return false;
            auto &element = it.value();
            if (!target.contains(element.id)) target.insert(element.id, std::move(element));
            else {
                // Identical geometry/tags were already deduplicated above. Keep
                // the latest known source metadata; unknown is the minimum sentinel.
                auto &kept = target[element.id];
                if (element.timestampMs > kept.timestampMs) kept.timestampMs = element.timestampMs;
            }
            it = source.erase(it);
        }
        return true;
    };
    if (!append(out.nodes, in.nodes) || !append(out.ways, in.ways) || !append(out.relations, in.relations)) return false;
    unite(out.bounds, in.bounds); unite(out.nodeExtent, in.nodeExtent);
    return true;
}
}

ExportWorker::ExportWorker(QObject *parent) : QObject(parent) {}
void ExportWorker::setSourceFile(const QString &path) { m_sourcePaths = {path}; }
void ExportWorker::setSourceFiles(const QStringList &paths) { m_sourcePaths = paths; }
void ExportWorker::setOutputFile(const QString &path) { m_outputPath = path; }
void ExportWorker::cancel() { m_cancel.store(true, std::memory_order_relaxed); }
void ExportWorker::run()
{
    QElapsedTimer timer; timer.start();
    const auto fail = [this](const QString &message) {
        emit exportFailed(m_cancel.load() ? tr("导出已取消") : message);
    };
    if (m_cancel.load()) { fail({}); return; }
    if (m_sourcePaths.isEmpty()) { fail(tr("请先勾选左侧需要导出的文件图层。")); return; }
    const QString suffix = QFileInfo(m_outputPath).suffix().toLower();
    auto target = m_target;
    if (!target && (suffix == "geojson" || suffix == "sqlite")) {
        target.emplace();
        target->kind = suffix == "geojson" ? osm::io::SpatialTarget::GeoJson : osm::io::SpatialTarget::Spatialite;
        target->path = m_outputPath;
    }
    if (!target && suffix != QLatin1String("osmx") && suffix != QLatin1String("json")
        && suffix != QLatin1String("osmnav")) {
        fail(tr("不支持的导出格式（支持 .osmx、.json、.osmnav、.geojson 和 .sqlite）")); return;
    }
    const QFileInfo outputInfo(m_outputPath);
    for (const auto &path : m_sourcePaths) {
        const QFileInfo inputInfo(path);
        if (inputInfo.absoluteFilePath().compare(outputInfo.absoluteFilePath(), Qt::CaseInsensitive) == 0 ||
            (outputInfo.exists() && inputInfo.canonicalFilePath() == outputInfo.canonicalFilePath())) {
            fail(tr("不能覆盖源文件，请选择其他导出文件名。")); return;
        }
    }
    try {
        osm::OsmData data;
        QString error;
        int fromWorkspace = 0;
        std::unique_ptr<osm::io::SpatialExport> writer;
        if (target) writer = std::make_unique<osm::io::SpatialExport>(*target, &m_cancel);
        qint64 nodes = 0, ways = 0, relations = 0;
        const bool navigationExport = suffix == QLatin1String("osmnav");
        const int readBudget = navigationExport ? 55 : 70;
        for (qsizetype i = 0; i < m_sourcePaths.size(); ++i) {
            if (m_cancel.load()) { fail({}); return; }
            const auto &path = m_sourcePaths[i];
            osm::OsmData incoming;
            if (const auto snapshot = m_snapshots.value(path)) {
                // 工作区快照优先：里面有用户在编辑器里改过的内容，也有自动清洗
                // 的结果。这一支走到文件读取就等于把清洗结果丢了
                (i == 0 ? data : incoming) = *snapshot;
                ++fromWorkspace;
            } else if (const auto cached = osm::io::cachedParsedData(path)) {
                // The cache validates canonical path, size and modification time.
                // Qt containers share storage until merge needs to change them.
                (i == 0 ? data : incoming) = *cached;
            } else {
                QFile file(path);
                if (!file.open(QIODevice::ReadOnly)) { fail(tr("无法打开源文件 %1：%2").arg(path, file.errorString())); return; }
                auto &destination = i == 0 ? data : incoming;
                const auto progress = [this, i, readBudget](double p) {
                    emit progressChanged(int(readBudget * (i + std::clamp(p, 0.0, 1.0) * 0.9) / m_sourcePaths.size()));
                };
                bool read = false;
                if (QFileInfo(path).suffix().compare(QLatin1String("osmx"), Qt::CaseInsensitive) == 0) {
                    osm::io::OsmBinaryReader reader;
                    read = reader.read(file, destination, &error, progress, &m_cancel);
                } else {
                    auto parser = osm::OsmParser::createForPath(path);
                    if (!parser) { fail(tr("不支持的源文件格式：%1").arg(path)); return; }
                    read = parser->parse(file, destination, &error, progress, &m_cancel);
                }
                if (!read) { fail(tr("读取 %1 失败：%2").arg(path, error)); return; }
            }
            if (writer) {
                auto &layer = i ? incoming : data;
                nodes += layer.nodes.size();
                ways += layer.ways.size();
                relations += layer.relations.size();
                writer->addLayer(path, layer, m_crs.value(path, QStringLiteral("EPSG:4326")), [this, i](double p) {
                    emit progressChanged(int(90 * (i + p) / m_sourcePaths.size()));
                });
                layer = {};
                continue;
            }
            if (navigationExport && m_crs.contains(path) && m_crs[path] != "EPSG:4326") {
                auto &layer = i ? incoming : data;
                const auto *crs = core::findCrs(m_crs[path]);
                if (!crs) { fail(tr("未知坐标系：%1").arg(m_crs[path])); return; }
                layer.bounds = {}; layer.nodeExtent = {};
                for (auto &node : layer.nodes) {
                    if (m_cancel.load()) { fail({}); return; }
                    core::LonLat ll;
                    if (!core::fromCrs(*crs,{node.lon,node.lat},&ll)) { fail(tr("导航坐标转换失败")); return; }
                    node.lon = ll.lon; node.lat = ll.lat;
                    auto &b = layer.nodeExtent;
                    if (!b.valid) b = {true,ll.lat,ll.lon,ll.lat,ll.lon};
                    else { b.minLat = std::min(b.minLat,ll.lat); b.maxLat = std::max(b.maxLat,ll.lat);
                           b.minLon = std::min(b.minLon,ll.lon); b.maxLon = std::max(b.maxLon,ll.lon); }
                }
                layer.bounds = layer.nodeExtent;
            }
            if (i && !merge(data, incoming, m_cancel)) { fail({}); return; }
            emit progressChanged(int(readBudget * (i + 1) / m_sourcePaths.size()));
        }
        if (writer) {
            writer->finish();
            emit reportReady(writer->counts().summary());
            emit progressChanged(100);
            emit exportFinished(m_outputPath, timer.elapsed(), nodes, ways, relations, fromWorkspace);
            return;
        }
        data.sourceFile = m_sourcePaths.join(QLatin1Char('\n'));
        if (m_cancel.load()) { fail({}); return; }
        QSaveFile output(m_outputPath);
        if (!output.open(QIODevice::WriteOnly)) {
            // 目标被占用是「导出后文件还是旧的」的头号原因：写入没有发生，
            // 磁盘上留着上一次的内容，用户只会觉得导出没生效
            fail(tr("无法写入输出文件：%1（若该文件正被其他程序打开，请关闭后重试，"
                    "或另存为新的文件名）").arg(output.errorString()));
            return;
        }
        bool written = false;
        if (suffix == QLatin1String("osmnav")) {
            osm::nav::NavDataset navigation;
            osm::nav::NavBuildReport report;
            if (!osm::nav::buildNavDataset(data, navigation, &report, &error)) {
                fail(tr("导航数据规范化失败：%1").arg(error)); return;
            }
            if (m_cancel.load()) { fail({}); return; }
            emit progressChanged(60);
            osm::nav::NavWriter writer;
            written = writer.write(output, navigation, &error, [this](double p) {
                emit progressChanged(60 + int(std::clamp(p, 0.0, 1.0) * 39));
            }, &m_cancel);
        } else if (suffix == QLatin1String("osmx")) {
            osm::io::OsmBinaryWriter writer;
            written = writer.write(output, data, &error);
        } else {
            osm::io::OsmJsonExporter writer;
            written = writer.write(output, data, &error, [this](double p) {
                emit progressChanged(70 + int(std::clamp(p, 0.0, 1.0) * 29));
            }, &m_cancel);
        }
        if (!written || m_cancel.load()) { fail(tr("写入失败：%1").arg(error)); return; }
        if (!output.commit()) {
            fail(tr("保存失败：%1（目标文件可能正被其他程序占用，覆盖未完成，"
                    "磁盘上仍是上一次的内容）").arg(output.errorString()));
            return;
        }
        emit progressChanged(100);
        emit exportFinished(m_outputPath, timer.elapsed(), qint64(data.nodes.size()),
                            qint64(data.ways.size()), qint64(data.relations.size()),
                            fromWorkspace);
    } catch (const std::exception &e) {
        fail(tr("导出失败（请检查可用内存与数据）：%1").arg(QString::fromUtf8(e.what())));
    }
}
