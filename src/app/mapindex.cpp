#include "mapscene.h"
#include <algorithm>
#include <cmath>

namespace app {
namespace {
constexpr double MinSpan = 1e-7;
int cell(double value, double minimum, double span)
{
    const double normalized = (value - minimum) / std::max(span, MinSpan);
    return std::max(0, std::min(MapScene::GridSize - 1,
                               int(std::floor(std::clamp(normalized, 0.0, 1.0) * MapScene::GridSize))));
}
QRect cells(const MapScene &scene, const QRectF &rect)
{
    return MapScene::cellsFor(scene.bounds, rect);
}
bool outside(const MapScene &scene, const QRectF &rect)
{
    const auto &b = scene.bounds;
    return !b.valid || rect.right() < b.minLon || rect.left() > b.maxLon
        || rect.bottom() < b.minLat || rect.top() > b.maxLat;
}
// Index lists contain ascending feature ordinals. Dense views can contain the
// same road in dozens of cells: mark once and enumerate bits in painter order,
// rather than sorting all duplicate entries. Tiny queries keep the cheaper sort.
QVector<int> uniqueCandidates(const QVector<QVector<int>> &index,
                              const QVector<int> &large, const QRect &range, qsizetype count)
{
    qsizetype entries = large.size();
    for (int y = range.top(); y <= range.bottom(); ++y)
        for (int x = range.left(); x <= range.right(); ++x)
            entries += index[y * MapScene::GridSize + x].size();
    QVector<int> result;
    if (!entries) return result;
    result.reserve(std::min(entries, count));
    const auto visit = [&](const auto &append) {
        for (int id : large) append(id);
        for (int y = range.top(); y <= range.bottom(); ++y)
            for (int x = range.left(); x <= range.right(); ++x)
                for (int id : index[y * MapScene::GridSize + x]) append(id);
    };
    if (entries < std::max<qsizetype>(256, count / 32)) {
        result.reserve(entries);
        result += large;
        for (int y = range.top(); y <= range.bottom(); ++y)
            for (int x = range.left(); x <= range.right(); ++x)
                result += index[y * MapScene::GridSize + x];
        std::sort(result.begin(), result.end());
        result.erase(std::unique(result.begin(), result.end()), result.end());
    } else {
        QVector<quint64> bits((count + 63) / 64, 0);
        auto *words = bits.data();
        visit([&](int id) { words[id / 64] |= quint64(1) << (id % 64); });
        for (qsizetype i = 0; i < bits.size(); ++i) {
            quint64 word = words[i];
            while (word) {
                result.append(int(i * 64 + qCountTrailingZeroBits(word)));
                word &= word - 1;
            }
        }
    }
    return result;
}
QVector<int> query(const MapScene &scene, const QRectF &viewport,
                   const QVector<QVector<int>> &index, bool features)
{
    if (outside(scene, viewport))
        return {};
    QVector<int> result;
    // A file-wide view needs every feature exactly once. Expanding grid cells
    // and sorting millions of duplicated entries is slower and uses much more
    // memory than the original draw itself.
    const auto &bounds = scene.bounds;
    if (features && viewport.left() <= bounds.minLon && viewport.right() >= bounds.maxLon
        && viewport.top() <= bounds.minLat && viewport.bottom() >= bounds.maxLat) {
        result.reserve(scene.features.size());
        for (int i = 0; i < scene.features.size(); ++i)
            result.append(i);
        return result;
    }
    if (index.isEmpty()) {
        // Also support small scenes created by clients without preparing an index.
        const int count = int(features ? scene.features.size() : scene.points.size());
        result.reserve(count);
        for (int i = 0; i < count; ++i)
            result.append(i);
        return result;
    }
    const auto range = cells(scene, viewport);
    if (features)
        return uniqueCandidates(index, scene.largeFeatures, range, scene.features.size());
    for (int y = range.top(); y <= range.bottom(); ++y)
        for (int x = range.left(); x <= range.right(); ++x)
            result += index[y * MapScene::GridSize + x];
    return result;
}

// Radial reduction retains subpath endpoints/closure. Every dropped vertex is
// within tolerance of a retained vertex; original paths remain for close zooms.
QPainterPath reduced(const QPainterPath &path, double tolerance)
{
    QPainterPath result;
    result.setFillRule(path.fillRule());
    QVector<QPointF> subpath;
    const double squared = tolerance * tolerance;
    auto flush = [&] {
        if (subpath.isEmpty())
            return;
        QVector<QPointF> kept;
        kept.append(subpath.first());
        for (qsizetype i = 1; i + 1 < subpath.size(); ++i) {
            const auto delta = subpath[i] - kept.last();
            if (delta.x() * delta.x() + delta.y() * delta.y() >= squared)
                kept.append(subpath[i]);
        }
        if (subpath.size() > 1)
            kept.append(subpath.last());
        const bool closed = subpath.size() > 2 && subpath.first() == subpath.last();
        if (closed && kept.size() < 4)
            kept = subpath;
        result.moveTo(kept.first());
        for (qsizetype i = 1; i < kept.size(); ++i)
            result.lineTo(kept[i]);
        if (closed)
            result.closeSubpath();
        subpath.clear();
    };
    for (int i = 0; i < path.elementCount(); ++i) {
        const auto e = path.elementAt(i);
        if (e.isMoveTo())
            flush();
        subpath.append(QPointF(e.x, e.y));
    }
    flush();
    return result;
}
} // namespace

QVector<int> MapScene::queryFeatures(const QRectF &viewport) const
{
    return query(*this, viewport, featureCells, true);
}
QVector<int> MapScene::queryPoints(const QRectF &viewport) const
{
    return query(*this, viewport, pointCells, false);
}

QRect MapScene::cellsFor(const osm::Bounds &bounds, const QRectF &rect)
{
    return QRect(QPoint(cell(rect.left(), bounds.minLon, bounds.maxLon - bounds.minLon),
                        cell(rect.top(), bounds.minLat, bounds.maxLat - bounds.minLat)),
                 QPoint(cell(rect.right(), bounds.minLon, bounds.maxLon - bounds.minLon),
                        cell(rect.bottom(), bounds.minLat, bounds.maxLat - bounds.minLat)));
}

QVector<int> MapScene::queryLabels(const QRectF &viewport) const
{
    if (labels.isEmpty() || outside(*this, viewport))
        return {};
    // 没有索引（客户端自行构造的轻量场景）时退化为全量，由放置阶段再做裁剪。
    if (labelCells.isEmpty()) {
        QVector<int> all;
        all.reserve(labels.size());
        for (int i = 0; i < labels.size(); ++i)
            all.append(i);
        return all;
    }
    const auto &b = bounds;
    // 整幅可见：直接全给。展开网格再排序去重的代价比原绘制还高。
    if (viewport.left() <= b.minLon && viewport.right() >= b.maxLon
        && viewport.top() <= b.minLat && viewport.bottom() >= b.maxLat) {
        QVector<int> all;
        all.reserve(labels.size());
        for (int i = 0; i < labels.size(); ++i)
            all.append(i);
        return all;
    }
    const auto range = cellsFor(b, viewport);
    return uniqueCandidates(labelCells, labelLarge, range, labels.size());
}

bool prepareMapScene(MapScene &scene, std::atomic_bool *cancel, std::function<void(double)> progress)
{
    scene.featureCells.clear();
    scene.pointCells.clear();
    scene.largeFeatures.clear();
    scene.overviewFeatures.clear();
    if (!scene.bounds.valid)
        return true;
    scene.featureCells.resize(MapScene::GridSize * MapScene::GridSize);
    scene.pointCells.resize(MapScene::GridSize * MapScene::GridSize);
    const double span = std::max({scene.bounds.maxLon - scene.bounds.minLon,
                                  scene.bounds.maxLat - scene.bounds.minLat, MinSpan});
    scene.overviewTolerances = {span / 2048.0, span / 8192.0};
    for (int i = 0; i < scene.features.size(); ++i) {
        if (cancel && cancel->load(std::memory_order_relaxed))
            return false;
        if (progress && ((i & 16383) == 0)) progress(.65 * double(i) / std::max<qsizetype>(1, scene.features.size()));
        auto &feature = scene.features[i];
        if (feature.style == MapFeature::MajorRoad || feature.style == MapFeature::Waterway
            || feature.style == MapFeature::Water)
            scene.overviewFeatures.append(i);
        const auto range = cells(scene, feature.bounds);
        // Large polygons/long roads go into one shared list instead of hundreds
        // of cells. This bounds index memory even with province-sized relations.
        if (range.width() * range.height() > 64)
            scene.largeFeatures.append(i);
        else
            for (int y = range.top(); y <= range.bottom(); ++y)
                for (int x = range.left(); x <= range.right(); ++x)
                    scene.featureCells[y * MapScene::GridSize + x].append(i);
        if (feature.path.elementCount() > 32) {
            feature.overviewPaths[1] = reduced(feature.path, scene.overviewTolerances[1]);
            feature.overviewPaths[0] = reduced(feature.overviewPaths[1], scene.overviewTolerances[0] - scene.overviewTolerances[1]);
        }
    }
    if (scene.overviewFeatures.isEmpty()) {
        const int step = std::max(1, int((scene.features.size() + 11999) / 12000));
        for (int i = 0; i < scene.features.size(); i += step)
            scene.overviewFeatures.append(i);
    }
    for (int i = 0; i < scene.points.size(); ++i) {
        if (cancel && cancel->load(std::memory_order_relaxed))
            return false;
        const auto point = scene.points[i];
        if (progress && ((i & 65535) == 0)) progress(.65 + .35 * double(i) / std::max<qsizetype>(1, scene.points.size()));
        const auto &b = scene.bounds;
        const int x = cell(point.x(), b.minLon, b.maxLon - b.minLon);
        const int y = cell(point.y(), b.minLat, b.maxLat - b.minLat);
        scene.pointCells[y * MapScene::GridSize + x].append(i);
    }
    // 标注候选最后建：它按 features 下标引用几何，必须在特征重排（buildMapScene
    // 里的分组排序）和网格索引都稳定之后。失败只可能是取消。
    return buildLabels(scene, cancel);
}
} // namespace app
