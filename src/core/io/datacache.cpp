#include "datacache.h"
#include "io/format/osmbinaryreader.h"
#include "io/parser/osmparser.h"
#include <QDateTime>
#include <QFile>
#include <QFileInfo>
#include <QMutex>
#include <QMutexLocker>
#include <QRunnable>
#include <QThreadPool>
#include <utility>
#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace osm::io {
namespace {
struct Signature {
    QString path; qint64 size = -1, modified = -1;
    bool operator==(const Signature &b) const { return path == b.path && size == b.size && modified == b.modified; }
};
Signature signature(const QString &path)
{
    QFileInfo info(path);
    if (!info.exists() || !info.isFile()) return {};
    auto canonical = info.canonicalFilePath();
#ifdef Q_OS_WIN
    canonical = canonical.toCaseFolded();
#endif
    return {canonical, info.size(), info.lastModified().toMSecsSinceEpoch()};
}
QMutex mutex;
Signature retainedSignature;
std::shared_ptr<const OsmData> retained;
void dispose(std::shared_ptr<const OsmData> data)
{
    if (data) QThreadPool::globalInstance()->start(QRunnable::create([data = std::move(data)] {}));
}
bool withinBudget(const OsmData &data)
{
    const quint64 estimate = quint64(data.nodes.size()) * 160 + quint64(data.ways.size()) * 320 + quint64(data.relations.size()) * 640;
    quint64 budget = quint64(2) << 30;
#ifdef Q_OS_WIN
    MEMORYSTATUSEX state{}; state.dwLength = sizeof(state);
    if (GlobalMemoryStatusEx(&state)) {
        budget = state.ullTotalPhys / 4;
        if (state.ullAvailPhys < state.ullTotalPhys / 8) return false;
    }
#endif
    return estimate <= budget;
}
}
void discardParsedData(const QString &path)
{
    const auto requested = path.isEmpty() ? Signature{} : signature(path);
    std::shared_ptr<const OsmData> old;
    {
        QMutexLocker lock(&mutex);
        if (!path.isEmpty() && retainedSignature.path != requested.path) return;
        old.swap(retained); retainedSignature = {};
    }
    dispose(std::move(old));
}
bool retainParsedData(const QString &path, std::shared_ptr<const OsmData> data)
{
    if (!data || data->summaryOnly || !withinBudget(*data)) return false;
    const auto key = signature(path);
    if (key.path.isEmpty()) return false;
    std::shared_ptr<const OsmData> old;
    {
        QMutexLocker lock(&mutex);
        old.swap(retained); retained = std::move(data); retainedSignature = key;
    }
    dispose(std::move(old)); return true;
}
std::shared_ptr<const OsmData> cachedParsedData(const QString &path)
{
    const auto key = signature(path);
    QMutexLocker lock(&mutex);
    return !key.path.isEmpty() && key == retainedSignature ? retained : nullptr;
}
std::shared_ptr<const OsmData> loadAnalysisData(const QString &path, QString *error,
    std::function<void(double)> progress, std::atomic_bool *cancel,
    std::function<void(const QString &)> phase, bool *reused)
{
    return loadAnalysisData(path, error, std::move(progress), cancel, std::move(phase), reused,
                            ParsedCachePolicy::Refresh);
}

std::shared_ptr<const OsmData> loadAnalysisData(const QString &path, QString *error,
    std::function<void(double)> progress, std::atomic_bool *cancel,
    std::function<void(const QString &)> phase, bool *reused, ParsedCachePolicy cachePolicy)
{
    if (reused) *reused = false;
    const auto stopped = [&] {
        if (!cancel || !cancel->load(std::memory_order_relaxed)) return false;
        if (error) *error = QStringLiteral("检查已取消"); return true;
    };
    if (stopped()) return {};
    if (auto hit = cachedParsedData(path)) {
        if (phase) phase(QStringLiteral("复用最近一次解析数据"));
        if (reused) *reused = true;
        if (progress) progress(1);
        return stopped() ? nullptr : hit;
    }
    if (cachePolicy == ParsedCachePolicy::Refresh)
        discardParsedData();
    if (phase) phase(QStringLiteral("读取检查所需数据"));
    const auto before = signature(path);
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) { if (error) *error = file.errorString(); return {}; }
    auto data = std::make_shared<OsmData>(); bool ok = false;
    if (QFileInfo(path).suffix().compare(QLatin1String("osmx"), Qt::CaseInsensitive) == 0) {
        OsmBinaryReader reader; ok = reader.read(file, *data, error, progress, cancel);
    } else if (auto parser = OsmParser::createForPath(path)) ok = parser->parse(file, *data, error, progress, cancel);
    else if (error) *error = QStringLiteral("不支持的文件格式（支持 .osm、.pbf、.osmx）");
    if (!ok || stopped()) return {};
    if (!(before == signature(path))) { if (error) *error = QStringLiteral("读取期间源文件发生变化，请重新解析"); return {}; }
    if (cachePolicy == ParsedCachePolicy::Refresh)
        retainParsedData(path, data);
    return data;
}
}
