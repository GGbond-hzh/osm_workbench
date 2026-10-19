#pragma once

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
};

struct MapRenderFrame {
    QImage image;
    QTransform transform;
    quint64 revision = 0;
    qsizetype featureCandidates = 0;
    qsizetype pointCandidates = 0;
    qint64 elapsedNanoseconds = 0;
    bool complete = true;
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
