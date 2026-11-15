#include "maprenderer.h"
#include <QElapsedTimer>
#include <QLineF>
#include <QPainter>
#include <algorithm>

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
    frame.complete = false;
    frame.revision = request.revision;
    frame.transform = request.transform;
    frame.image = QImage(QSize(qRound(request.size.width() * request.devicePixelRatio),
                               qRound(request.size.height() * request.devicePixelRatio)),
                         QImage::Format_ARGB32_Premultiplied);
    frame.image.setDevicePixelRatio(request.devicePixelRatio);
    frame.image.fill(Qt::transparent);
    auto files = request.fileLayers;
    if (files.isEmpty() && request.scene)
        files.append({QString(), request.scene, request.layers});
    QPainter painter(&frame.image);
    const QRectF screen(QPointF(), request.size);
    const auto viewport = request.transform.inverted().mapRect(screen.adjusted(-4, -4, 4, 4));
    // 概览与细节帧用同一套样式，只是丢弃线型/宽度：这一遍的职责是「尽快给出
    // 形状」，颜色必须与最终画面一致，否则放大时会觉得换了一张地图。
    std::array<QVector<QLineF>, kStyleCategoryCount> batches;
    std::array<QColor, kStyleCategoryCount> penColors{};
    auto flush = [&] {
        for (int i = 0; i < kStyleCategoryCount; ++i) {
            if (batches[size_t(i)].isEmpty())
                continue;
            painter.setPen(QPen(penColors[size_t(i)], 1));
            painter.drawLines(batches[size_t(i)].constData(), int(batches[size_t(i)].size()));
            batches[size_t(i)].clear();
        }
    };
    for (const auto &file : files) {
        if (!file.scene || obsolete())
            continue;
        const auto &scene = *file.scene;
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
        const auto &indices = scene.overviewFeatures;
        const int count = indices.isEmpty() ? int(scene.features.size()) : int(indices.size());
        // This is a bounded visual preview, never the source for QA or export.
        // Even province-sized files show context before the full-detail frame.
        const int step = std::max(1, (count + 11999) / 12000);
        for (int i = 0; i < count; i += step) {
            if (obsolete())
                return {};
            const auto &feature = scene.features[indices.isEmpty() ? i : indices[i]];
            if (!(mask & (1 << feature.layer)))
                continue;
            const int category = std::clamp(int(feature.style), 0, kStyleCategoryCount - 1);
            if (hidden[size_t(category)])
                continue;
            const auto &b = feature.bounds;
            if (b.right() < viewport.left() || b.left() > viewport.right()
                || b.bottom() < viewport.top() || b.top() > viewport.bottom())
                continue;
            const auto &path = feature.overviewPaths[0].isEmpty() ? feature.path : feature.overviewPaths[0];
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
                flush();
        }
        flush();
        if ((mask & 1) && style.point.visible
            && (scene.points.size() < 2000 || request.zoom >= 8)) {
            QColor pointColor = style.point.filled ? style.point.fill : style.point.stroke;
            pointColor.setAlphaF(std::clamp(pointColor.alphaF() * style.point.opacity * style.opacity,
                                            0.0, 1.0));
            painter.setPen(QPen(pointColor, 1));
            const int step = std::max(1, int((scene.points.size() + 7999) / 8000));
            for (int i = 0; i < scene.points.size(); i += step) {
                if (obsolete())
                    return {};
                if (viewport.contains(scene.points[i]))
                    painter.drawPoint(request.transform.map(scene.points[i]));
            }
        }
    }
    painter.end();
    if (obsolete())
        return {};
    frame.elapsedNanoseconds = timer.nsecsElapsed();
    return frame;
}
} // namespace app
