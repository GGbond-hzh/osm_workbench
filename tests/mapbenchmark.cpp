#include "maprenderer.h"
#include "io/parser/osmparser.h"
#include <QElapsedTimer>
#include <QFile>
#include <QGuiApplication>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <cstdio>
#include <algorithm>

// Standalone Release benchmark; timings are diagnostic, never pass/fail gates.
int main(int argc, char **argv)
{
    qputenv("QT_QPA_PLATFORM", "offscreen");
    QGuiApplication application(argc, argv);
    const auto args = application.arguments();
    QJsonObject report;
    const bool quick = args.contains("--quick");
    QElapsedTimer timer;
    std::shared_ptr<const app::MapScene> scene;
    if (args.size() > 1) {
        QFile input(args[1]);
        QString error;
        auto parser = osm::OsmParser::createForPath(args[1]);
        osm::OsmData data;
        timer.start();
        if (!input.open(QIODevice::ReadOnly) || !parser || !parser->parse(input, data, &error)) {
            std::fprintf(stderr, "%s\n", qPrintable(error));
            return 1;
        }
        report["parse_ms"] = timer.nsecsElapsed() / 1e6;
        timer.restart();
        scene = app::buildMapScene(data);
        report["scene_ms"] = timer.nsecsElapsed() / 1e6;
        report["input"] = args[1];
    } else {
        auto synthetic = std::make_shared<app::MapScene>();
        synthetic->bounds = {true, 0, 0, 64, 64};
        for (int i = 0; i < 100000; ++i) {
            app::MapFeature feature;
            feature.id = i + 1;
            feature.style = app::MapFeature::Road;
            const double x = (i % 1000) * .055, y = (i / 1000) * .55;
            feature.path.moveTo(x, y);
            feature.path.lineTo(x + 5, y + 5);
            feature.bounds = feature.path.boundingRect();
            synthetic->features.append(std::move(feature));
        }
        app::prepareMapScene(*synthetic);
        scene = synthetic;
        report["input"] = "synthetic-100k-overlapping-roads";
    }
    if (!scene) return 2;
    report["features"] = qint64(scene->features.size());
    report["points"] = qint64(scene->points.size());
    const auto &b = scene->bounds;
    const QRectF extent(b.minLon, b.minLat, b.maxLon-b.minLon, b.maxLat-b.minLat);
    QJsonArray queries;
    for (double fraction : {.95, .5, .05}) {
        const QRectF view(extent.center() - QPointF(extent.width()*fraction/2, extent.height()*fraction/2),
                          extent.size()*fraction);
        QVector<double> timings;
        qsizetype candidates = 0;
        for (int repeat = 0; repeat < 11; ++repeat) {
            timer.restart();
            candidates = scene->queryFeatures(view).size();
            const double ms = timer.nsecsElapsed()/1e6;
            if (repeat) timings.append(ms);
        }
        std::sort(timings.begin(), timings.end());
        queries.append(QJsonObject{{"fraction", fraction}, {"median_ms", timings[5]},
                                   {"candidates", qint64(candidates)}});
    }
    report["queries"] = queries;
    QJsonArray frames;
    for (double zoom : (args.size() > 1 ? QVector<double>{1.0, 8.0, 64.0} : QVector<double>{})) {
        app::MapRenderRequest request;
        request.scene = scene;
        request.size = QSize(1280, 800);
        request.zoom = zoom;
        const double scale = std::min(1200/extent.width(), 720/extent.height()) * zoom;
        request.transform = QTransform(scale, 0, 0, -scale,
            640-extent.center().x()*scale, 400+extent.center().y()*scale);
        for (bool labels : {false, true}) {
            request.labelOptions.enabled = labels;
            QVector<double> timings;
            app::MapRenderFrame frame;
            for (int repeat = 0; repeat < (quick ? 1 : 4); ++repeat) {
                frame = app::renderMapFrame(request);
                if (repeat || quick) timings.append(frame.elapsedNanoseconds / 1e6);
            }
            std::sort(timings.begin(), timings.end());
            frames.append(QJsonObject{{"zoom", zoom}, {"labels", labels},
                {"median_ms", timings[timings.size()/2]}, {"features", qint64(frame.featureCandidates)},
                {"label_candidates", qint64(frame.labelCandidates)}, {"placed", frame.placed.size()}});
        }
    }
    report["frames"] = frames;
    const QByteArray json = QJsonDocument(report).toJson();
    std::fwrite(json.constData(), 1, size_t(json.size()), stdout);
}
