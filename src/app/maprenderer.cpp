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
    // Reuse style objects for all features instead of parsing hex colors and
    // allocating pens for every path in every frame.
    const QColor strokes[] = {
        dark ? QColor("#294339").darker(110) : QColor("#d8e8cb").darker(110),
        dark ? QColor("#244d68").darker(110) : QColor("#aad3e5").darker(110),
        dark ? QColor("#8b7867") : QColor("#b6a393"),
        dark ? QColor("#7d8995") : QColor("#a4a6a7"),
        dark ? QColor("#4e9bc2") : QColor("#78b8d5"),
        dark ? QColor("#b5a9b8") : QColor("#777777"),
        dark ? QColor("#bdc4cb") : QColor("#ffffff"),
        dark ? QColor("#e6b965") : QColor("#f4bd6b")
    };
    const QColor fills[] = {
        dark ? QColor("#294339") : QColor("#d8e8cb"),
        dark ? QColor("#244d68") : QColor("#aad3e5"),
        dark ? QColor("#625449") : QColor("#d9c5b6"),
        dark ? QColor("#303c38") : QColor("#e8e9df")
    };
    const double widths[] = {.8, .8, .8, .8, 1.3, .8, 1.6, 2.5};
    std::array<QPen, 8> pens;
    for (int i = 0; i < 8; ++i) {
        pens[i] = QPen(strokes[i], widths[i], Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
        pens[i].setCosmetic(true);
    }
    QPainter painter(&frame.image);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setClipRect(QRectF(QPointF(), request.size));
    painter.setWorldTransform(request.transform);
    for (const auto &file : files) {
        if (obsolete(request))
            return {};
        if (!file.scene || !(file.elements & request.layers))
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
        const auto candidates = scene.queryFeatures(visible);
        frame.featureCandidates += candidates.size();
        QPainterPath lineBatch;
        int batchStyle = -1;
        auto flushLines = [&] {
            if (lineBatch.isEmpty())
                return;
            painter.setPen(pens[batchStyle]);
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
            if (!(layers & (1 << feature.layer)))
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
            const auto &path = level >= 0 && !feature.overviewPaths[level].isEmpty()
                ? feature.overviewPaths[level] : feature.path;
            if (feature.area) {
                flushLines();
                painter.setPen(pens[style]);
                painter.setBrush(QBrush(fills[std::min(style, 3)]));
                painter.drawPath(path);
            } else {
                // Separate subpaths preserve gaps/missing references. Limit each
                // batch so a newly requested view can interrupt a long render.
                if (batchStyle != style || lineBatch.elementCount() >= 8192)
                    flushLines();
                batchStyle = style;
                lineBatch.addPath(path);
            }
        }
        if (obsolete(request))
            return {};
        flushLines();
        painter.resetTransform();
        if ((layers & 1) && (scene.densePoints || scene.points.size() < 2000 || request.zoom >= 8)) {
            const auto candidates = scene.queryPoints(visible);
            frame.pointCandidates += candidates.size();
            QSet<quint64> occupied;
            painter.setPen(Qt::NoPen);
            painter.setBrush(dark ? QColor("#78b6cf") : QColor("#487c95"));
            for (int index : candidates) {
            if ((++visited & 255) == 0)
                publish();
                if (obsolete(request))
                    return {};
                const auto point = scene.points[index];
                if (!visible.contains(point))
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
                painter.drawEllipse(pixel, 1.0, 1.0);
            }
        }
    } // file layers, bottom to top
    // 标注是所有图层都画完之后的独立一遍：跨图层统一排序，上层文件的标注
    // 不会仅因为后画就压住下层的。全部用屏幕逻辑像素，字号与避让间距不随缩放变形。
    if (!obsolete(request) && request.labelOptions.enabled) {
        painter.setWorldTransform(QTransform());
        LabelPlacer placer(request.size, request.devicePixelRatio, request.transform,
                           request.labelOptions, dark);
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
    qsizetype count = request.scene ? request.scene->features.size() : 0;
    for (const auto &file : request.fileLayers)
        if (file.scene)
            count += file.scene->features.size();
    QImage overview;
    if (count > 20000) {
        auto preview = renderMapOverview(request);
        if (preview.image.isNull() || obsolete(request))
            return;
        overview = preview.image;
        emit rendered(std::move(preview));
    }
    auto frame = renderMapFrame(request, [this, &overview, &request](MapRenderFrame partial) {
        if (obsolete(request))
            return;
        if (!overview.isNull()) {
            QImage combined = overview.copy();
            QPainter painter(&combined);
            painter.drawImage(0, 0, partial.image);
            painter.end();
            partial.image = std::move(combined);
        }
        emit rendered(std::move(partial));
    });
    if (!frame.image.isNull() && !obsolete(request))
        emit rendered(std::move(frame));
}
} // namespace app
