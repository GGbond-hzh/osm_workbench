#include "maprenderer.h"
#include <QElapsedTimer>
#include <QPainter>
#include <QSet>
#include <algorithm>
#include <cmath>

namespace app {
namespace {
bool obsolete(const MapRenderRequest &request)
{
    return request.latestRevision
        && request.latestRevision->load(std::memory_order_relaxed) != request.revision;
}
}

MapRenderFrame renderMapFrame(const MapRenderRequest &request, MapProgress progress)
{
    if (obsolete(request) || request.size.isEmpty())
        return {};
    QElapsedTimer timer;
    timer.start();
    MapRenderFrame frame;
    frame.revision = request.revision;
    frame.transform = request.transform;
    frame.image = QImage(QSize(qRound(request.size.width() * request.devicePixelRatio),
                               qRound(request.size.height() * request.devicePixelRatio)),
                         QImage::Format_ARGB32_Premultiplied);
    frame.image.setDevicePixelRatio(request.devicePixelRatio);
    frame.image.fill(Qt::transparent);
    qint64 lastPublish = 0;
    auto publish = [&] {
        if (!progress || obsolete(request) || timer.elapsed() - lastPublish < 100)
            return;
        auto partial = frame;
        partial.image = frame.image.copy(); // deep copy: worker keeps painting
        partial.complete = false;
        partial.elapsedNanoseconds = timer.nsecsElapsed();
        progress(std::move(partial));
        lastPublish = timer.elapsed();
    };
    int visited = 0;
    auto files = request.fileLayers;
    if (files.isEmpty() && request.scene)
        files.append({QString(), request.scene, request.layers});
    if (files.isEmpty())
        return frame;
    bool invertible = false;
    const auto inverse = request.transform.inverted(&invertible);
    if (!invertible)
        return {};
    const QRectF visible = inverse.mapRect(QRectF(QPointF(), request.size).adjusted(-8, -8, 8, 8));
    const double sx = std::abs(request.transform.m11());
    const double sy = std::abs(request.transform.m22());
    const bool dark = request.dark;
    QPainter painter(&frame.image);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setClipRect(QRectF(QPointF(), request.size));
    painter.setWorldTransform(request.transform);
    for (const auto &file : files) {
        if (obsolete(request))
            return {};
        if (!file.scene || !(file.elements & request.layers))
            continue;
        // 样式按图层解析一次，不随要素重复构造画笔/画刷：这是逐帧路径上最值得
        // 省的地方。resolveLayerStyle 让未自定义的预设跟随深/浅色主题。
        const LayerStyle style = resolveLayerStyle(file.style ? *file.style : LayerStyle{},
                                                   dark);
        if (style.opacity <= 0.001)
            continue;
        if (style.minZoom > 0.0 && request.zoom < style.minZoom)
            continue;
        if (style.maxZoom > 0.0 && request.zoom > style.maxZoom)
            continue;
        const auto &scene = *file.scene;
        const int layers = file.elements & request.layers;
        int level = -1;
        for (int i = 0; i < 2; ++i)
            if (scene.overviewTolerances[i] * std::max(sx, sy) <= 0.8) {
                level = i;
                break;
            }
        painter.setWorldTransform(request.transform);
        std::array<QPen, kStyleCategoryCount> pens;
        std::array<QBrush, kStyleCategoryCount> brushes;
        std::array<bool, kStyleCategoryCount> hidden{};
        for (int i = 0; i < kStyleCategoryCount; ++i) {
            const auto &symbol = style.symbol(i);
            QColor stroke = symbol.stroke;
            stroke.setAlphaF(std::clamp(stroke.alphaF() * symbol.opacity * style.opacity, 0.0, 1.0));
            pens[size_t(i)] = QPen(stroke, symbol.width, symbol.lineStyle, Qt::RoundCap,
                                   Qt::RoundJoin);
            pens[size_t(i)].setCosmetic(true);
            QColor fill = symbol.fill;
            fill.setAlphaF(std::clamp(fill.alphaF() * symbol.opacity * style.opacity, 0.0, 1.0));
            brushes[size_t(i)] = symbol.filled ? QBrush(fill) : QBrush(Qt::NoBrush);
            hidden[size_t(i)] = !symbol.visible;
        }
        const auto candidates = scene.queryFeatures(visible);
        frame.featureCandidates += candidates.size();
        QPainterPath lineBatch;
        int batchStyle = -1;
        auto flushLines = [&] {
            if (lineBatch.isEmpty() || batchStyle < 0)
                return;
            painter.setPen(pens[size_t(batchStyle)]);
            painter.setBrush(Qt::NoBrush);
            painter.drawPath(lineBatch);
            lineBatch = QPainterPath();
        };
        for (int index : candidates) {
            if ((++visited & 255) == 0)
                publish();
            if (obsolete(request))
                return {};
            const auto &feature = scene.features[index];
            if (!(layers & (1 << feature.layer)) || !file.includesFeature(feature))
                continue;
            const auto &b = feature.bounds;
            if (b.right() < visible.left() || b.left() > visible.right()
                || b.bottom() < visible.top() || b.top() > visible.bottom())
                continue;
            const double pixelWidth = b.width() * sx;
            const double pixelHeight = b.height() * sy;
            // Objects smaller than a pixel do not contribute useful geometry at
            // this scale. Restore them automatically when the user zooms in.
            const double minimumAreaSize = feature.style == MapFeature::Building ? 1.5 : .7;
            if (feature.area && pixelWidth < minimumAreaSize && pixelHeight < minimumAreaSize)
                continue;
            if (!feature.area && feature.style != MapFeature::MajorRoad && feature.style != MapFeature::Waterway
                && pixelWidth < .7 && pixelHeight < .7)
                continue;
            const int style = int(feature.style);
            if (hidden[size_t(style)])
                continue;
            const auto &path = level >= 0 && !feature.overviewPaths[level].isEmpty()
                ? feature.overviewPaths[level] : feature.path;
            if (feature.area) {
                flushLines();
                painter.setPen(pens[size_t(style)]);
                painter.setBrush(brushes[size_t(style)]);
                painter.drawPath(path);
            } else {
                // Separate subpaths preserve gaps/missing references. Limit each
                // batch so a newly requested view can interrupt a long render.
                // Large stroke outlines make Qt's rasterizer spend much more
                // time sorting overlapping edges. Bound opaque batches tightly.
                // Translucent strokes keep their original grouping because
                // splitting an overlap into separate draws changes its alpha.
                const int batchLimit = pens[size_t(style)].color().alpha() == 255 ? 128 : 8192;
                if (batchStyle != style || lineBatch.elementCount() >= batchLimit)
                    flushLines();
                batchStyle = style;
                lineBatch.addPath(path);
            }
        }
        if (obsolete(request))
            return {};
        flushLines();
        painter.resetTransform();
        if ((layers & 1) && style.point.visible
            && (scene.densePoints || scene.points.size() < 2000 || request.zoom >= 8)) {
            const auto candidates = scene.queryPoints(visible);
            frame.pointCandidates += candidates.size();
            QSet<quint64> occupied;
            QColor pointColor = style.point.filled ? style.point.fill : style.point.stroke;
            pointColor.setAlphaF(std::clamp(pointColor.alphaF() * style.point.opacity * style.opacity,
                                            0.0, 1.0));
            const double pointRadius = std::max(0.5, style.point.pointSize * 0.5);
            painter.setPen(Qt::NoPen);
            painter.setBrush(pointColor);
            for (int index : candidates) {
                if ((++visited & 255) == 0)
                    publish();
                if (obsolete(request))
                    return {};
                const auto point = scene.points[index];
                if (!file.includesPoint(index) || !visible.contains(point))
                    continue;
                const auto pixel = request.transform.map(point);
                // Keep dense vertex clouds legible without changing picking or
                // the underlying data. All dimensions are screen-space pixels.
                const auto x = qint32(std::floor(pixel.x() / 6));
                const auto y = qint32(std::floor(pixel.y() / 6));
                const quint64 cell = (quint64(quint32(x)) << 32) | quint32(y);
                if (occupied.contains(cell))
                    continue;
                occupied.insert(cell);
                painter.drawEllipse(pixel, pointRadius, pointRadius);
            }
        }
    } // file layers, bottom to top
    // 标注是所有图层都画完之后的独立一遍：跨图层统一排序，上层文件的标注
    // 不会仅因为后画就压住下层的。全部用屏幕逻辑像素，字号与避让间距不随缩放变形。
    if (!obsolete(request) && request.labelOptions.enabled) {
        painter.setWorldTransform(QTransform());
        LabelPlacer placer(request.size, request.devicePixelRatio, request.transform,
                           request.labelOptions, dark, [&request] { return obsolete(request); });
        for (const auto &file : files) {
            const int fileLayers = file.elements & request.layers;
            if (file.scene && fileLayers)
                placer.addScene(*file.scene, fileLayers);
        }
        frame.labelCandidates = placer.candidateCount();
        frame.placed = placer.solve();
        frame.labelScale = placer.sizeScale();
        placer.draw(painter, frame.placed);
    }
    painter.end();
    if (obsolete(request))
        return {};
    frame.elapsedNanoseconds = timer.nsecsElapsed();
    return frame;
}

void MapRenderWorker::render(MapRenderRequest request)
{
    if (request.adaptiveDetail) {
        auto frame = renderMapOverview(request);
        if (obsolete(request))
            return;
        if (frame.image.isNull())
            frame = renderMapFrame(request);
        if (!frame.image.isNull() && !obsolete(request))
            emit rendered(std::move(frame));
        return;
    }

    qsizetype count = request.scene ? request.scene->features.size() : 0;
    for (const auto &file : request.fileLayers)
        if (file.scene)
            count += file.scene->features.size();
    QImage overview;
    if (request.needsOverview && count > 20000) {
        auto preview = renderMapOverview(request);
        if (preview.image.isNull() || obsolete(request))
            return;
        overview = preview.image;
        emit rendered(std::move(preview));
    }
    MapProgress progress;
    if (request.needsOverview) progress = [this, &overview, &request](MapRenderFrame partial) {
        if (obsolete(request) || !request.needsOverview)
            return;
        if (!overview.isNull()) {
            QImage combined = overview.copy();
            QPainter painter(&combined);
            painter.drawImage(0, 0, partial.image);
            painter.end();
            partial.image = std::move(combined);
        }
        emit rendered(std::move(partial));
    };
    auto frame = renderMapFrame(request, std::move(progress));
    if (!frame.image.isNull() && !obsolete(request))
        emit rendered(std::move(frame));
}
} // namespace app
