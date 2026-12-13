#include "maprenderer.h"
#include <QElapsedTimer>
#include <QLineF>
#include <QPainter>
#include <algorithm>
#include <cmath>

namespace app {
MapRenderFrame renderMapOverview(const MapRenderRequest &request)
{
    auto obsolete = [&] {
        return request.latestRevision && request.latestRevision->load(std::memory_order_relaxed) != request.revision;
    };
    if (obsolete() || request.size.isEmpty())
        return {};
    QElapsedTimer timer;
    timer.start();
    MapRenderFrame frame;
    frame.complete = request.adaptiveDetail;
    frame.generalized = request.adaptiveDetail;
    frame.revision = request.revision;
    frame.transform = request.transform;
    auto files = request.fileLayers;
    if (files.isEmpty() && request.scene)
        files.append({QString(), request.scene, request.layers});
    const QRectF screen(QPointF(), request.size);
    bool invertible = false;
    const auto inverse = request.transform.inverted(&invertible);
    if (!invertible)
        return {};
    const auto viewport = inverse.mapRect(screen.adjusted(-4, -4, 4, 4));
    const auto onScreen = [&viewport](const QRectF &bounds) {
        return bounds.right() >= viewport.left() && bounds.left() <= viewport.right()
            && bounds.bottom() >= viewport.top() && bounds.top() <= viewport.bottom();
    };

    QVector<QVector<int>> visibleFeatures(files.size());
    QVector<QVector<int>> visiblePoints(files.size());
    if (request.adaptiveDetail) {
        qsizetype featureCount = 0;
        qsizetype pointCount = 0;
        for (qsizetype i = 0; i < files.size(); ++i) {
            const auto &file = files[i];
            const int mask = file.elements & request.layers;
            if (obsolete())
                return {};
            if (!file.scene || !mask)
                continue;
            const auto &scene = *file.scene;
            if (mask & ~1) {
                auto &features = visibleFeatures[i];
                features = scene.queryFeatures(viewport);
                features.removeIf([&](int index) {
                    const auto &feature = scene.features[index];
                    return !(mask & (1 << feature.layer)) || !file.includesFeature(feature)
                        || !onScreen(feature.bounds);
                });
                featureCount += features.size();
            }
            if (mask & 1) {
                auto &points = visiblePoints[i];
                points = scene.queryPoints(viewport);
                points.removeIf([&](int index) {
                    return !file.includesPoint(index) || !viewport.contains(scene.points[index]);
                });
                pointCount += points.size();
            }
        }
        if (featureCount <= 16000 && pointCount <= 24000)
            return {};
        frame.featureCandidates = featureCount;
        frame.pointCandidates = pointCount;
    }

    const auto makeImage = [&] {
        QImage image(QSize(qRound(request.size.width() * request.devicePixelRatio),
                           qRound(request.size.height() * request.devicePixelRatio)),
                     QImage::Format_ARGB32_Premultiplied);
        image.setDevicePixelRatio(request.devicePixelRatio);
        image.fill(Qt::transparent);
        return image;
    };
    frame.image = makeImage();
    QPainter painter(&frame.image);
    using Version = MapSceneLayer::Version;
    const auto hasVersion = [&](Version version) {
        return std::any_of(files.cbegin(), files.cend(), [version](const MapSceneLayer &file) {
            return file.version == version;
        });
    };
    const bool overlayVersions = request.adaptiveDetail && hasVersion(Version::Before) && hasVersion(Version::After);
    QImage beforeImage, afterImage;
    QPainter beforePainter, afterPainter;
    if (overlayVersions) {
        beforeImage = makeImage();
        afterImage = makeImage();
        beforePainter.begin(&beforeImage);
        afterPainter.begin(&afterImage);
    }

    // 概览与细节帧用同一套样式，只是丢弃线型/宽度：这一遍的职责是「尽快给出
    // 形状」，颜色必须与最终画面一致，否则放大时会觉得换了一张地图。
    std::array<QVector<QLineF>, kStyleCategoryCount> batches;
    std::array<QColor, kStyleCategoryCount> penColors{};
    auto flush = [&](QPainter &target) {
        for (int i = 0; i < kStyleCategoryCount; ++i) {
            if (batches[size_t(i)].isEmpty())
                continue;
            target.setPen(QPen(penColors[size_t(i)], 1));
            target.drawLines(batches[size_t(i)].constData(), int(batches[size_t(i)].size()));
            batches[size_t(i)].clear();
        }
    };
    for (qsizetype fileIndex = 0; fileIndex < files.size(); ++fileIndex) {
        const auto &file = files[fileIndex];
        if (!file.scene || obsolete())
            continue;
        const auto &scene = *file.scene;
        auto &target = !overlayVersions ? painter
            : file.version == Version::Before ? beforePainter : file.version == Version::After ? afterPainter : painter;
        const int mask = file.elements & request.layers;
        const LayerStyle style = resolveLayerStyle(file.style ? *file.style : LayerStyle{},
                                                  request.dark);
        if (style.opacity <= 0.001)
            continue;
        if (style.minZoom > 0.0 && request.zoom < style.minZoom)
            continue;
        if (style.maxZoom > 0.0 && request.zoom > style.maxZoom)
            continue;
        std::array<bool, kStyleCategoryCount> hidden{};
        for (int i = 0; i < kStyleCategoryCount; ++i) {
            const auto &symbol = style.symbol(i);
            QColor color = symbol.stroke;
            color.setAlphaF(std::clamp(color.alphaF() * symbol.opacity * style.opacity, 0.0, 1.0));
            penColors[size_t(i)] = color;
            hidden[size_t(i)] = !symbol.visible;
        }
        const auto &indices = request.adaptiveDetail ? visibleFeatures[fileIndex] : scene.overviewFeatures;
        const bool indexed = request.adaptiveDetail || !indices.isEmpty();
        const qsizetype count = indexed ? indices.size() : scene.features.size();
        // Only a dense viewport is sampled. Zooming in or filtering the list lets
        // the detailed renderer restore every visible object automatically.
        const qsizetype budget = request.adaptiveDetail ? 6500 : 12000;
        const qsizetype step = std::max<qsizetype>(1, (count + budget - 1) / budget);
        const double scale = std::max(std::abs(request.transform.m11()), std::abs(request.transform.m22()));
        int level = 0;
        if (request.adaptiveDetail) {
            level = -1;
            for (int i = 0; i < int(scene.overviewTolerances.size()); ++i) {
                if (scene.overviewTolerances[i] * scale <= 1.2) {
                    level = i;
                    break;
                }
            }
        }
        for (qsizetype i = 0; i < count; i += step) {
            if (obsolete())
                return {};
            const auto &feature = scene.features[indexed ? indices[i] : i];
            if (!(mask & (1 << feature.layer)) || !file.includesFeature(feature))
                continue;
            const int category = std::clamp(int(feature.style), 0, kStyleCategoryCount - 1);
            if (hidden[size_t(category)])
                continue;
            if (!onScreen(feature.bounds))
                continue;
            const auto &path = level >= 0 && !feature.overviewPaths[level].isEmpty()
                ? feature.overviewPaths[level] : feature.path;
            // Very complex relation outlines are deferred to the progressive
            // detail pass; never draw their bounding boxes as invented geometry.
            if (path.elementCount() > 20000)
                continue;
            auto &lines = batches[size_t(category)];
            QPointF previous;
            bool connected = false;
            for (int j = 0; j < path.elementCount(); ++j) {
                const auto e = path.elementAt(j);
                const auto pixel = request.transform.map(QPointF(e.x, e.y));
                if (e.isMoveTo() || !connected) {
                    previous = pixel;
                    connected = true;
                    continue;
                }
                const auto delta = pixel - previous;
                if (delta.x() * delta.x() + delta.y() * delta.y() < 1 && j + 1 < path.elementCount()
                    && !path.elementAt(j + 1).isMoveTo())
                    continue;
                // Liang clipping is left to QPainter; only viewport-near
                // segments enter its rasterizer, including horizontal lines.
                if (std::max(previous.x(), pixel.x()) >= -4 && std::min(previous.x(), pixel.x()) <= request.size.width()+4
                    && std::max(previous.y(), pixel.y()) >= -4 && std::min(previous.y(), pixel.y()) <= request.size.height()+4)
                    lines.append(QLineF(previous, pixel));
                previous = pixel;
            }
            qsizetype total = 0;
            for (const auto &batch : batches)
                total += batch.size();
            if (total > 4096)
                flush(target);
        }
        flush(target);
        if ((mask & 1) && style.point.visible
            && (request.adaptiveDetail || scene.points.size() < 2000 || request.zoom >= 8)) {
            QColor pointColor = style.point.filled ? style.point.fill : style.point.stroke;
            pointColor.setAlphaF(std::clamp(pointColor.alphaF() * style.point.opacity * style.opacity,
                                            0.0, 1.0));
            target.setPen(QPen(pointColor, 1));
            const auto &points = visiblePoints[fileIndex];
            const qsizetype pointCount = request.adaptiveDetail ? points.size() : scene.points.size();
            const qsizetype budget = request.adaptiveDetail ? 3000 : 8000;
            const qsizetype step = std::max<qsizetype>(1, (pointCount + budget - 1) / budget);
            for (qsizetype i = 0; i < pointCount; i += step) {
                if (obsolete())
                    return {};
                const int index = request.adaptiveDetail ? points[i] : int(i);
                if (file.includesPoint(index) && viewport.contains(scene.points[index]))
                    target.drawPoint(request.transform.map(scene.points[index]));
            }
        }
    }
    if (overlayVersions) {
        beforePainter.end();
        afterPainter.end();
        const int band = std::max(1, qRound(4 * request.devicePixelRatio));
        const int stroke = std::max(1, int(std::ceil(request.devicePixelRatio)));
        const int width = beforeImage.width();
        for (int y = 0; y < beforeImage.height(); ++y) {
            if (obsolete())
                return {};
            auto *oldPixels = reinterpret_cast<QRgb *>(beforeImage.scanLine(y));
            const auto *newPixels = reinterpret_cast<const QRgb *>(afterImage.constScanLine(y));
            for (int x = 0; x < width; ++x) {
                if (!qAlpha(newPixels[x]))
                    continue;
                if (!qAlpha(oldPixels[x])) {
                    oldPixels[x] = newPixels[x];
                    continue;
                }
                // Stripe shared pixels along the stroke's local orientation.
                // Each output pixel keeps one source color at its true location.
                const bool horizontal = (x >= stroke && qAlpha(newPixels[x - stroke]))
                                     || (x + stroke < width && qAlpha(newPixels[x + stroke]));
                const int position = horizontal ? x : y;
                const int across = (horizontal ? y : x) / stroke;
                // Stagger parallel strokes so a dense area does not turn into
                // synchronized bands across the whole map.
                const int phase = int(qHash(uint(across)) % size_t(2 * band));
                if (((position + phase) / band) % 2)
                    oldPixels[x] = newPixels[x];
            }
        }
        painter.drawImage(0, 0, beforeImage);
    }
    painter.end();
    if (obsolete())
        return {};
    frame.elapsedNanoseconds = timer.nsecsElapsed();
    return frame;
}
} // namespace app
