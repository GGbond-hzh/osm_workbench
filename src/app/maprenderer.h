#pragma once

#include "labelplacer.h"
#include "mapscene.h"
#include <QImage>
#include <QObject>
#include <QTransform>
#include <functional>

namespace app {

struct MapRenderRequest {
    std::shared_ptr<const MapScene> scene;
    QVector<MapSceneLayer> fileLayers; // bottom to top, each in the same lon/lat frame
    std::shared_ptr<std::atomic<quint64>> latestRevision;
    quint64 revision = 0;
    QTransform transform;
    QSize size;
    double devicePixelRatio = 1;
    double zoom = 1;
    int layers = 7;
    bool dark = false;
    // A transformed cached frame already gives context during navigation.
    bool needsOverview = true;
    bool adaptiveDetail = false;
    LabelPlacementOptions labelOptions;
};

struct MapRenderFrame {
    QImage image;
    QTransform transform;
    quint64 revision = 0;
    qsizetype featureCandidates = 0;
    qsizetype pointCandidates = 0;
    qsizetype labelCandidates = 0;
    // 本帧标注实际采用的字号倍率（随缩放级别与要素密度自适应）。
    double labelScale = 1.0;
    // 本帧落位的标注（屏幕坐标）。主线程用它做点击拾取，避免重算一遍布局。
    QVector<PlacedLabel> placed;
    qint64 elapsedNanoseconds = 0;
    bool complete = true;
    bool generalized = false;
};

// QImage-only rasterization: safe on a worker thread, no QWidget/QPixmap access.
using MapProgress = std::function<void(MapRenderFrame)>;
MapRenderFrame renderMapFrame(const MapRenderRequest &request, MapProgress progress = {});
MapRenderFrame renderMapOverview(const MapRenderRequest &request);

class MapRenderWorker : public QObject {
    Q_OBJECT
public slots:
    void render(app::MapRenderRequest request);
signals:
    void rendered(app::MapRenderFrame frame);
};

} // namespace app

Q_DECLARE_METATYPE(app::MapRenderRequest)
Q_DECLARE_METATYPE(app::MapRenderFrame)
