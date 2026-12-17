#include "datacomparison.h"

#include "data/geometry/CoordinateTransform.h"
#include "io/datacache.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QSaveFile>
#include <QScopeGuard>
#include <QSet>
#include <QStringList>
#include <QTextStream>
#include <QThread>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <future>
#include <system_error>
#include <utility>
#include <vector>
#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace app {
namespace {

using namespace osm::diff;

QString tr(const char *text)
{
    return QCoreApplication::translate("DataComparison", text);
}

struct FileStamp {
    QString path;
    qint64 bytes = 0;
    QDateTime modified;

    bool operator==(const FileStamp &other) const
    {
        return path == other.path && bytes == other.bytes && modified == other.modified;
    }
};

FileStamp stamp(const QString &path)
{
    const QFileInfo info(path);
    return {info.canonicalFilePath(), info.size(), info.lastModified()};
}

bool canReadInParallel(const FileStamp &before, const FileStamp &after)
{
    const auto isOsmx = [](const FileStamp &file) {
        return file.bytes > 0 && file.path.endsWith(QLatin1String(".osmx"), Qt::CaseInsensitive);
    };
    if (before.path == after.path || !isOsmx(before) || !isOsmx(after) || QThread::idealThreadCount() < 2)
        return false;
#ifdef Q_OS_WIN
    MEMORYSTATUSEX state{};
    state.dwLength = sizeof(state);
    if (GlobalMemoryStatusEx(&state)) {
        constexpr quint64 reserve = quint64(512) << 20;
        const auto available = std::min(state.ullAvailPhys, state.ullAvailPageFile);
        const auto bytes = quint64(before.bytes) + quint64(after.bytes);
        // The large-snapshot benchmark peaked at roughly four times the combined
        // OSMX size. Allow five times plus headroom for concurrent table growth.
        return available > reserve && bytes <= (available - reserve) / 5;
    }
#endif
    return false;
}

struct SnapshotPair {
    std::shared_ptr<const osm::OsmData> before;
    std::shared_ptr<const osm::OsmData> after;
    QString error;
    bool started = false;
};

SnapshotPair readSnapshotsInParallel(const FileStamp &before, const FileStamp &after,
                                     const std::atomic_bool &cancel, const ComparisonProgress &progress)
{
    using namespace std::chrono_literals;
    using osm::io::ParsedCachePolicy;

    struct ReadResult {
        std::shared_ptr<const osm::OsmData> data;
        QString error;
    };
    std::atomic_bool stop{cancel.load(std::memory_order_relaxed)};
    std::atomic<int> failedSide{-1};
    std::array<std::atomic<double>, 2> fractions{};
    const auto cachedBefore = osm::io::cachedParsedData(before.path);
    const auto readSide = [&](size_t side, const FileStamp &file, ParsedCachePolicy policy) {
        ReadResult result;
        const auto setProgress = [&](double fraction) {
            fractions[side].store(fraction, std::memory_order_relaxed);
        };
        try {
            if (side == 0 && cachedBefore && !stop.load(std::memory_order_relaxed)) {
                result.data = cachedBefore;
                setProgress(1.0);
            } else {
                result.data = osm::io::loadAnalysisData(file.path, &result.error, setProgress,
                                                      &stop, {}, nullptr, policy);
            }
        } catch (const std::exception &error) {
            result.error = QString::fromLocal8Bit(error.what());
        }
        if (!result.data && !stop.exchange(true))
            failedSide.store(int(side));
        return result;
    };

    std::array<std::future<ReadResult>, 2> readers;
    const auto stopReaders = qScopeGuard([&] { stop.store(true); });
    try {
        // Only the newer snapshot refreshes the shared one-file analysis cache.
        readers[0] = std::async(std::launch::async, readSide, 0, std::cref(before), ParsedCachePolicy::ReadOnly);
        readers[1] = std::async(std::launch::async, readSide, 1, std::cref(after), ParsedCachePolicy::Refresh);
    } catch (const std::system_error &) {
        return {};
    }

    const auto stage = tr("并行读取旧版和新版");
    const double totalBytes = double(before.bytes) + double(after.bytes);
    int lastPercent = 0;
    if (progress)
        progress(lastPercent, stage);
    for (auto &reader : readers) {
        // Publish from the comparison worker, so clients receive ordered callbacks
        // even when both readers report progress at once.
        do {
            if (cancel.load())
                stop.store(true);
            const double bytes = fractions[0].load(std::memory_order_relaxed) * double(before.bytes)
                               + fractions[1].load(std::memory_order_relaxed) * double(after.bytes);
            const int percent = std::clamp(int(bytes * 50 / totalBytes), 0, 49);
            if (progress && percent > lastPercent) {
                progress(percent, stage);
                lastPercent = percent;
            }
        } while (reader.wait_for(15ms) != std::future_status::ready);
    }

    auto oldFile = readers[0].get();
    auto newFile = readers[1].get();
    SnapshotPair pair{std::move(oldFile.data), std::move(newFile.data), {}, true};
    const auto failure = failedSide.load();
    if (failure == 0)
        pair.error = oldFile.error.isEmpty() ? tr("无法读取旧版。") : tr("无法读取旧版：%1").arg(oldFile.error);
    else if (failure == 1)
        pair.error = newFile.error.isEmpty() ? tr("无法读取新版。") : tr("无法读取新版：%1").arg(newFile.error);
    return pair;
}

void extend(osm::Bounds &bounds, const osm::Bounds &other)
{
    if (!other.valid)
        return;
    if (!bounds.valid) {
        bounds = other;
        return;
    }
    bounds.minLon = std::min(bounds.minLon, other.minLon);
    bounds.minLat = std::min(bounds.minLat, other.minLat);
    bounds.maxLon = std::max(bounds.maxLon, other.maxLon);
    bounds.maxLat = std::max(bounds.maxLat, other.maxLat);
}

bool comparableExtents(const osm::Bounds &a, const osm::Bounds &b)
{
    if (!a.valid || !b.valid)
        return true;
    const auto overlaps = [](double a0, double a1, double b0, double b1) {
        const double overlap = std::min(a1, b1) - std::max(a0, b0);
        const double span = std::max(a1, b1) - std::min(a0, b0);
        return overlap >= span * 0.8 - 1e-8;
    };
    return overlaps(a.minLon, a.maxLon, b.minLon, b.maxLon)
        && overlaps(a.minLat, a.maxLat, b.minLat, b.maxLat);
}

ComparisonSide makeSide(const osm::OsmData &data, const Change &change, const MapObjectGeometry &geometry)
{
    ComparisonSide side;
    side.present = true;
    side.complete = geometry.complete;
    side.bounds = geometry.bounds;
    switch (change.type) {
    case ElementType::Node:
        side.tags = data.nodes.constFind(change.id)->tags;
        break;
    case ElementType::Way: {
        const auto it = data.ways.constFind(change.id);
        side.tags = it->tags;
        side.nodeIds = it->nodeIds;
        break;
    }
    case ElementType::Relation: {
        const auto it = data.relations.constFind(change.id);
        side.tags = it->tags;
        side.members = it->members;
        break;
    }
    }
    return side;
}

std::optional<ComparisonMovement> comparisonMovement(const Change &change, const ComparisonDetail &detail,
                                                      QHash<qint64, ComparisonMovement> &movedNodes,
                                                      const std::atomic_bool &cancel)
{
    if (change.kind != ChangeKind::Modified)
        return std::nullopt;
    if (change.type == ElementType::Node && change.reasons.testFlag(Reason::Coordinates)) {
        const auto &oldBounds = detail.before.bounds;
        const auto &newBounds = detail.after.bounds;
        if (!oldBounds.valid || !newBounds.valid)
            return std::nullopt;
        const QPointF before(oldBounds.minLon, oldBounds.minLat);
        const QPointF after(newBounds.minLon, newBounds.minLat);
        const auto distance = core::CoordinateTransform::distanceMeters({before.x(), before.y()},
                                                                        {after.x(), after.y()});
        const ComparisonMovement movement{change.id, before, after, distance};
        movedNodes.insert(change.id, movement);
        return movement;
    }
    if (change.type != ElementType::Way || movedNodes.isEmpty()
        || !change.reasons.testAnyFlags(Reason::ReferencedGeometry | Reason::References))
        return std::nullopt;

    // Modified nodes precede ways in the report. Reuse their positions and distance
    // rather than repeatedly looking up each way vertex in both full snapshots.
    const bool sameReferences = detail.before.nodeIds == detail.after.nodeIds;
    QSet<qint64> newIds;
    if (!sameReferences)
        newIds = QSet<qint64>(detail.after.nodeIds.cbegin(), detail.after.nodeIds.cend());
    std::optional<ComparisonMovement> largest;
    for (qint64 id : detail.before.nodeIds) {
        if (cancel.load(std::memory_order_relaxed))
            return std::nullopt;
        const auto moved = movedNodes.constFind(id);
        if (moved != movedNodes.cend() && (sameReferences || newIds.contains(id))
            && (!largest || moved->meters > largest->meters))
            largest = moved.value();
    }
    return largest;
}

void addGeometry(MapScene &scene, const Change &change, MapObjectGeometry geometry)
{
    if (!geometry.bounds.valid)
        return;
    if (change.type == ElementType::Node) {
        scene.points.append(QPointF(geometry.bounds.minLon, geometry.bounds.minLat));
        scene.pointIds.append(change.id);
        scene.pointChangeReasons.append(quint8(change.reasons.toInt()));
    } else {
        if (geometry.path.elementCount() < 2)
            return;
        MapFeature feature;
        feature.id = change.id;
        feature.changeReasons = quint8(change.reasons.toInt());
        feature.layer = int(change.type);
        feature.bounds = geometry.path.boundingRect();
        feature.path = std::move(geometry.path);
        feature.area = geometry.area;
        scene.features.append(std::move(feature));
    }
    extend(scene.bounds, geometry.bounds);
}

QString objectName(const ComparisonSide &side)
{
    for (const auto &tag : side.tags)
        if (tag.key == QLatin1String("name"))
            return tag.value;
    return {};
}

QString csv(QString text, bool fromData = false)
{
    if (fromData && !text.isEmpty()) {
        const auto first = text.trimmed().left(1);
        if ((!first.isEmpty() && QStringLiteral("=+-@").contains(first))
            || text.startsWith(u'\t') || text.startsWith(u'\r') || text.startsWith(u'\n'))
            text.prepend(u'\'');
    }
    return u'"' + text.replace(QLatin1Char('"'), QStringLiteral("\"\"")) + u'"';
}

} // namespace

std::shared_ptr<const DataComparison> compareFiles(const QString &beforePath, const QString &afterPath,
    bool sharedLocalIds, std::atomic_bool &cancel, ComparisonProgress progress)
{
    auto result = std::make_shared<DataComparison>();
    auto &report = result->report;
    const auto beforeStamp = stamp(beforePath);
    const auto afterStamp = stamp(afterPath);
    if (beforeStamp.path.isEmpty() || afterStamp.path.isEmpty()) {
        report.error = tr("请选择可读取的旧版与新版文件。");
        return result;
    }
    if (beforeStamp.path.endsWith(QLatin1String(".osh.pbf"), Qt::CaseInsensitive)
        || afterStamp.path.endsWith(QLatin1String(".osh.pbf"), Qt::CaseInsensitive)) {
        report.error = tr("请选择单时点快照。OSM 历史文件可以包含同一要素的多个版本。");
        return result;
    }
    result->beforePath = beforeStamp.path;
    result->afterPath = afterStamp.path;
    const auto update = [&](int total, const QString &stage) {
        if (progress)
            progress(total, stage);
    };
    SnapshotPair snapshots;
    if (canReadInParallel(beforeStamp, afterStamp))
        snapshots = readSnapshotsInParallel(beforeStamp, afterStamp, cancel, progress);
    if (!snapshots.started) {
        const auto read = [&](const FileStamp &file, int base, const QString &stage) {
            update(base, stage);
            return osm::io::loadAnalysisData(file.path, &snapshots.error,
                [&](double fraction) { update(base + int(fraction * 25), stage); }, &cancel);
        };
        snapshots.before = read(beforeStamp, 0, tr("读取旧版"));
        if (snapshots.before)
            snapshots.after = beforeStamp.path == afterStamp.path
                ? snapshots.before : read(afterStamp, 25, tr("读取新版"));
    }
    const auto &before = snapshots.before;
    const auto &after = snapshots.after;
    if (!before || !after || cancel.load()) {
        report.cancelled = cancel.load();
        report.error = snapshots.error;
        return result;
    }
    if (!(beforeStamp == stamp(beforePath)) || !(afterStamp == stamp(afterPath))) {
        report.error = tr("读取期间有输入文件发生变化，请重新对比。");
        return result;
    }
    result->differentExtent = !comparableExtents(before->bounds, after->bounds);
    update(50, tr("比较要素与引用"));
    result->matchLocalIds = sharedLocalIds || before == after;
    report = compare(*before, *after, result->matchLocalIds, &cancel,
        [&](double fraction) { update(50 + int(fraction * 25), tr("比较要素与引用")); });
    if (!report.ok())
        return result;

    const auto stage = tr("准备差异地图");
    update(75, stage);
    std::array<std::shared_ptr<MapScene>, size_t(ComparisonLayer::Count)> scenes;
    for (auto &scene : scenes)
        scene = std::make_shared<MapScene>();
    const auto &changes = std::as_const(report.changes);
    struct GeometryPair { MapObjectGeometry before, after; };
    std::vector<GeometryPair> geometry(size_t(changes.size()));
    // Geometry is independent by row. A small pool keeps costly relation
    // validation off the critical serial path without duplicating snapshots.
    const int workers = changes.size() < 16000 ? 1 : std::clamp(QThread::idealThreadCount(), 1, 4);
    std::atomic<qsizetype> nextRow{0};
    std::atomic<qsizetype> completedRows{0};
    const auto prepareRows = [&](bool publishProgress) {
        constexpr qsizetype batchSize = 512;
        while (!cancel.load(std::memory_order_relaxed)) {
            const auto first = nextRow.fetch_add(batchSize, std::memory_order_relaxed);
            const auto end = std::min(first + batchSize, changes.size());
            if (first >= end)
                return;
            for (auto row = first; row < end; ++row) {
                if (cancel.load(std::memory_order_relaxed))
                    return;
                const auto &change = changes.at(row);
                auto &pair = geometry[size_t(row)];
                if (change.kind != ChangeKind::Added)
                    pair.before = mapObjectGeometry(*before, change.type, change.id, &cancel);
                if (change.kind != ChangeKind::Removed)
                    pair.after = mapObjectGeometry(*after, change.type, change.id, &cancel);
            }
            const auto completed = completedRows.fetch_add(end - first, std::memory_order_relaxed) + end - first;
            if (publishProgress)
                update(75 + int(12.0 * double(completed) / double(changes.size())), stage);
        }
    };
    std::vector<std::future<void>> geometryWorkers;
    for (int i = 1; i < workers; ++i)
        geometryWorkers.push_back(std::async(std::launch::async, prepareRows, false));
    prepareRows(true);
    for (auto &worker : geometryWorkers)
        worker.get();

    QHash<qint64, ComparisonMovement> movedNodes;
    result->details.reserve(changes.size());
    for (qsizetype row = 0; row < changes.size(); ++row) {
        if (cancel.load()) {
            report.cancelled = true;
            return result;
        }
        if ((row & 2047) == 0)
            update(87 + int(5.0 * double(row) / double(changes.size())), stage);
        const auto &change = changes.at(row);
        for (size_t i = 0; i < comparisonReasonFlags.size(); ++i) {
            if (change.reasons.testFlag(comparisonReasonFlags[i]))
                result->reasonRows[i].append(row);
        }
        ComparisonDetail detail;
        auto [oldGeometry, newGeometry] = std::move(geometry[size_t(row)]);
        if (change.kind != ChangeKind::Added) {
            detail.before = makeSide(*before, change, oldGeometry);
            extend(result->bounds, oldGeometry.bounds);
        }
        if (change.kind != ChangeKind::Removed) {
            detail.after = makeSide(*after, change, newGeometry);
            extend(result->bounds, newGeometry.bounds);
        }
        detail.movement = comparisonMovement(change, detail, movedNodes, cancel);
        if ((detail.before.present && !detail.before.complete) || (detail.after.present && !detail.after.complete))
            ++result->incompleteGeometry;
        switch (change.kind) {
        case ChangeKind::Added:
            addGeometry(*scenes[size_t(ComparisonLayer::Added)], change, std::move(newGeometry));
            break;
        case ChangeKind::Removed:
            addGeometry(*scenes[size_t(ComparisonLayer::Removed)], change, std::move(oldGeometry));
            break;
        case ChangeKind::Modified:
            detail.sharedGeometry = !detail.movement && oldGeometry.path == newGeometry.path
                && oldGeometry.area == newGeometry.area;
            if (detail.sharedGeometry) {
                addGeometry(*scenes[size_t(ComparisonLayer::Shared)], change, std::move(newGeometry));
            } else {
                addGeometry(*scenes[size_t(ComparisonLayer::Previous)], change, std::move(oldGeometry));
                addGeometry(*scenes[size_t(ComparisonLayer::Modified)], change, std::move(newGeometry));
            }
            break;
        }
        result->details.append(std::move(detail));
    }
    for (size_t index = 0; index < scenes.size(); ++index) {
        auto &scene = *scenes[index];
        if (!scene.bounds.valid)
            continue;
        scene.densePoints = true;
        if (!prepareMapScene(scene, &cancel, [&](double fraction) {
            update(92 + int((double(index) + fraction) * 7 / double(scenes.size())), stage);
        })) {
            report.cancelled = true;
            return result;
        }
        result->scenes[index] = std::move(scenes[index]);
    }
    if (!result->bounds.valid) {
        extend(result->bounds, before->bounds);
        extend(result->bounds, after->bounds);
    }
    if (!(beforeStamp == stamp(beforePath)) || !(afterStamp == stamp(afterPath)))
        report.error = tr("对比期间有输入文件发生变化，请重新对比。");
    report.cancelled = cancel.load();
    if (report.ok())
        update(100, stage);
    return result;
}

QString comparisonTypeName(ElementType type)
{
    switch (type) {
    case ElementType::Node: return tr("节点");
    case ElementType::Way: return tr("路径");
    case ElementType::Relation: return tr("关系");
    }
    return {};
}

QString comparisonKindName(ChangeKind kind)
{
    switch (kind) {
    case ChangeKind::Added: return tr("新增");
    case ChangeKind::Removed: return tr("删除");
    case ChangeKind::Modified: return tr("修改");
    }
    return {};
}

QString comparisonReasonName(Reason reason)
{
    switch (reason) {
    case Reason::Tags: return tr("标签变更");
    case Reason::Coordinates: return tr("坐标移动");
    case Reason::References: return tr("节点序列或成员变更");
    case Reason::ReferencedGeometry: return tr("几何变化");
    case Reason::ReferenceAvailability: return tr("引用可用性变化或存在缺失引用");
    case Reason::NestedMemberImpact: return tr("嵌套关系成员受影响");
    }
    return {};
}

QString comparisonReasons(const Change &change)
{
    if (change.kind == ChangeKind::Added)
        return tr("仅新版包含");
    if (change.kind == ChangeKind::Removed)
        return tr("仅旧版包含");
    QStringList reasons;
    for (const auto reason : comparisonReasonFlags) {
        if (change.reasons.testFlag(reason))
            reasons.append(comparisonReasonName(reason));
    }
    return reasons.join(QStringLiteral("、"));
}

QString comparisonGeometryState(const ComparisonSide &side)
{
    if (!side.present)
        return tr("无此要素");
    if (!side.complete)
        return side.bounds.valid ? tr("部分可定位") : tr("无法解析");
    return side.bounds.valid ? tr("可定位") : tr("无可定位成员");
}

namespace {

template<class Equal>
std::optional<QVector<ReferenceChange>> alignReferenceEdits(qsizetype first, qsizetype oldCount,
                                                          qsizetype newCount, const Equal &equal)
{
    // Myers' frontier traces the shortest insert/delete script. Bound both
    // the trace and the comparisons because the detail view calls this on the GUI thread.
    constexpr qsizetype maxEdits = 256;
    constexpr qsizetype offset = maxEdits + 1;
    constexpr qsizetype comparisonBudget = 1'000'000;
    if (std::abs(oldCount - newCount) > maxEdits)
        return std::nullopt;

    QVector<qsizetype> frontier(2 * offset + 1, 0);
    QVector<QVector<qsizetype>> trace;
    qsizetype comparisons = 0;
    for (qsizetype depth = 0; depth <= maxEdits; ++depth) {
        trace.append(frontier);
        for (qsizetype diagonal = -depth; diagonal <= depth; diagonal += 2) {
            const auto cell = offset + diagonal;
            const auto insertion = diagonal == -depth
                || (diagonal != depth && frontier.at(cell - 1) < frontier.at(cell + 1));
            auto x = insertion ? frontier.at(cell + 1) : frontier.at(cell - 1) + 1;
            auto y = x - diagonal;
            while (x < oldCount && y < newCount) {
                if (++comparisons > comparisonBudget)
                    return std::nullopt;
                if (!equal(first + x, first + y))
                    break;
                ++x;
                ++y;
            }
            frontier[cell] = x;
            if (x != oldCount || y != newCount)
                continue;

            struct Edit {
                qsizetype position;
                bool insertion;
                bool followedByMatch;
            };
            QVector<Edit> reversed;
            for (qsizetype d = depth; d > 0; --d) {
                const auto k = x - y;
                const auto &previous = trace.at(d);
                const bool inserted = k == -d
                    || (k != d && previous.at(offset + k - 1) < previous.at(offset + k + 1));
                const auto previousK = k + (inserted ? 1 : -1);
                const auto previousX = previous.at(offset + previousK);
                const auto previousY = previousX - previousK;
                const auto position = inserted ? previousY : previousX;
                reversed.append(Edit{first + position, inserted, x - previousX > (inserted ? 0 : 1)});
                x = previousX;
                y = previousY;
            }

            // Present a contiguous deletion/insertion block as replacements
            // while retaining each side's original, independently indexed position.
            QVector<ReferenceChange> changes;
            QVector<qsizetype> deletions, insertions;
            const auto flush = [&] {
                for (qsizetype i = 0; i < std::max(deletions.size(), insertions.size()); ++i)
                    changes.append(ReferenceChange{deletions.value(i, -1), insertions.value(i, -1)});
                deletions.clear();
                insertions.clear();
            };
            for (auto edit = reversed.crbegin(); edit != reversed.crend(); ++edit) {
                auto &block = edit->insertion ? insertions : deletions;
                block.append(edit->position);
                if (edit->followedByMatch)
                    flush();
            }
            flush();
            return changes;
        }
    }
    return std::nullopt;
}

} // namespace

QVector<ReferenceChange> comparisonReferenceChanges(const ComparisonDetail &detail, bool matchLocalIds,
                                                    bool *positionOnly)
{
    if (positionOnly)
        *positionOnly = false;
    const auto positions = [positionOnly](const auto &before, const auto &after, const auto &equal) {
        qsizetype front = 0;
        qsizetype oldEnd = before.size();
        qsizetype newEnd = after.size();
        while (front < oldEnd && front < newEnd && equal(before.at(front), after.at(front)))
            ++front;
        // Anchor a common tail so that a single insertion or deletion does not
        // report every later item as a mismatch.
        while (oldEnd > front && newEnd > front && equal(before.at(oldEnd - 1), after.at(newEnd - 1))) {
            --oldEnd;
            --newEnd;
        }

        if (oldEnd > front && newEnd > front) {
            auto aligned = alignReferenceEdits(front, oldEnd - front, newEnd - front,
                [&](qsizetype a, qsizetype b) { return equal(before.at(a), after.at(b)); });
            if (aligned)
                return std::move(*aligned);
            if (positionOnly)
                *positionOnly = true;
        }

        QVector<ReferenceChange> changes;
        for (qsizetype i = front; i < std::max(oldEnd, newEnd); ++i) {
            const auto oldPos = i < oldEnd ? i : -1;
            const auto newPos = i < newEnd ? i : -1;
            if (oldPos < 0 || newPos < 0 || !equal(before.at(oldPos), after.at(newPos)))
                changes.append(ReferenceChange{oldPos, newPos});
        }
        return changes;
    };
    if (!detail.before.nodeIds.isEmpty() || !detail.after.nodeIds.isEmpty()) {
        return positions(detail.before.nodeIds, detail.after.nodeIds, [matchLocalIds](qint64 a, qint64 b) {
            return a == b && (a > 0 || matchLocalIds);
        });
    }
    return positions(detail.before.members, detail.after.members, [matchLocalIds](const auto &a, const auto &b) {
        return a.type == b.type && a.ref == b.ref && a.role == b.role
            && (a.ref > 0 || matchLocalIds);
    });
}

QString comparisonReferenceText(const ComparisonSide &side, qsizetype position)
{
    if (position < 0)
        return {};
    if (!side.nodeIds.isEmpty())
        return QString::number(side.nodeIds.at(position));
    const auto &member = side.members.at(position);
    return member.role.isEmpty()
        ? tr("%1 %2").arg(comparisonTypeName(member.type), QString::number(member.ref))
        : tr("%1 %2，角色 %3").arg(comparisonTypeName(member.type), QString::number(member.ref), member.role);
}

bool writeComparisonCsv(const QString &path, const DataComparison &comparison, QString &error,
                        const std::atomic_bool *cancel)
{
    const QFileInfo output(path);
    auto destination = output.canonicalFilePath();
    if (destination.isEmpty())
        destination = QDir::cleanPath(output.absoluteFilePath());
#ifdef Q_OS_WIN
    constexpr auto casing = Qt::CaseInsensitive;
#else
    constexpr auto casing = Qt::CaseSensitive;
#endif
    if (destination.compare(comparison.beforePath, casing) == 0
        || destination.compare(comparison.afterPath, casing) == 0) {
        error = tr("CSV 导出目标不能覆盖输入文件。");
        return false;
    }
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly)) {
        error = file.errorString();
        return false;
    }
    QTextStream stream(&file);
    stream.setGenerateByteOrderMark(true);
    stream << tr("变化,类型,OSM ID,原因,旧版名称,新版名称,旧版几何,新版几何,位移米,引用位置差异,引用对齐方式") << "\r\n";
    for (qsizetype row = 0; row < comparison.report.changes.size(); ++row) {
        if (cancel && cancel->load()) {
            error = tr("CSV 导出已取消。");
            return false;
        }
        const auto &change = comparison.report.changes.at(row);
        const auto &detail = comparison.details.at(row);
        QJsonArray references;
        bool positionOnly = false;
        if (change.kind != ChangeKind::Modified || change.reasons.testFlag(Reason::References)) {
            const auto edits = comparisonReferenceChanges(detail, comparison.matchLocalIds, &positionOnly);
            for (const auto &entry : edits) {
                if (cancel && cancel->load()) {
                    error = tr("CSV 导出已取消。");
                    return false;
                }
                const auto item = [](const ComparisonSide &side, qsizetype position) -> QJsonValue {
                    if (position < 0)
                        return QJsonValue::Null;
                    return QJsonArray{qint64(position + 1), comparisonReferenceText(side, position)};
                };
                references.append(QJsonArray{item(detail.before, entry.before), item(detail.after, entry.after)});
            }
        }
        stream << csv(comparisonKindName(change.kind)) << ',' << csv(comparisonTypeName(change.type))
               << ',' << change.id << ',' << csv(comparisonReasons(change))
               << ',' << csv(objectName(detail.before), true) << ',' << csv(objectName(detail.after), true)
               << ',' << csv(comparisonGeometryState(detail.before)) << ',' << csv(comparisonGeometryState(detail.after))
               << ',' << (change.type == ElementType::Node && detail.movement
                       ? QString::number(detail.movement->meters, 'f', 3) : QString())
               << ',' << csv(references.isEmpty() ? QString() : QString::fromUtf8(
                       QJsonDocument(references).toJson(QJsonDocument::Compact)))
               << ',' << csv(references.isEmpty() ? QString() : positionOnly ? tr("位置对照") : tr("编辑对齐"))
               << "\r\n";
    }
    stream.flush();
    if (stream.status() != QTextStream::Ok || !file.commit()) {
        error = file.errorString();
        return false;
    }
    return true;
}

} // namespace app
