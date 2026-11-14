// 临时开发工具：把一张地图渲染成 PNG，用于目视检查标注效果。验证完即删除。
#include "maprenderer.h"
#include "mapscene.h"
#include "data/osm/osmdata.h"
#include "io/parser/osmparser.h"

#include <QGuiApplication>
#include <QFile>
#include <QDebug>
#include <algorithm>
#include <cmath>

int main(int argc, char **argv)
{
    QGuiApplication app(argc, argv);
    if (argc < 3) {
        qWarning("usage: label_preview <input.osm|pbf> <output.png> [width height full]");
        return 2;
    }
    const QString input = QString::fromLocal8Bit(argv[1]);
    const QString output = QString::fromLocal8Bit(argv[2]);
    const int width = argc > 3 ? QString::fromLatin1(argv[3]).toInt() : 1200;
    const int height = argc > 4 ? QString::fromLatin1(argv[4]).toInt() : 800;
    const bool full = argc > 5;

    osm::OsmData data;
    QFile file(input);
    if (!file.open(QIODevice::ReadOnly)) {
        qWarning() << "cannot open" << input;
        return 1;
    }
    auto parser = osm::OsmParser::createForPath(input);
    QString error;
    if (!parser || !parser->parse(file, data, &error)) {
        qWarning() << "parse failed" << error;
        return 1;
    }
    auto scene = app::buildMapScene(data);
    if (!scene) {
        qWarning() << "scene build failed";
        return 1;
    }
    qInfo() << "features" << scene->features.size() << "points" << scene->points.size()
            << "labels" << scene->labels.size();

    const auto &b = scene->bounds;
    const double spanX = std::max(b.maxLon - b.minLon, 1e-9);
    const double spanY = std::max(b.maxLat - b.minLat, 1e-9);
    const double factor = std::min(width / spanX, height / spanY) * (full ? 1.0 : 0.85)
                        * (argc > 6 ? QString::fromLatin1(argv[6]).toDouble() : 1.0);
    const double sx = factor;
    const double sy = factor;
    // 第 8/9 个参数可以指定视图中心（经纬度），用来把大范围数据定位到某个城区。
    const double centerLon = argc > 9 ? QString::fromLatin1(argv[8]).toDouble() : (b.minLon + b.maxLon) / 2.0;
    const double centerLat = argc > 9 ? QString::fromLatin1(argv[9]).toDouble() : (b.minLat + b.maxLat) / 2.0;
    const QPointF center(centerLon, centerLat);

    QTransform transform(sx, 0, 0, -sy,
                         width / 2.0 - center.x() * sx,
                         height / 2.0 + center.y() * sy);

    {
        bool ok = false;
        const QTransform inverse = transform.inverted(&ok);
        const QRectF visible = inverse.mapRect(QRectF(QPointF(0, 0), QSizeF(width, height)));
        qInfo() << "invertible" << ok << "visible" << visible
                << "query" << scene->queryLabels(visible).size();
    }

    app::MapRenderRequest request;
    request.scene = scene;
    request.transform = transform;
    request.size = QSize(width, height);
    // 第 7 个参数是 devicePixelRatio，用来验证高分屏下字号是否被重复放大。
    request.devicePixelRatio = argc > 7 ? QString::fromLatin1(argv[7]).toDouble() : 1.0;
    request.zoom = full ? 18 : 17;
    request.layers = 7;
    request.labelOptions.maxLabels = 400;
    // OSM_LABEL_FIXED=1 关掉自适应字号，用于和基准字号做对比。
    request.labelOptions.dynamicSize = !qEnvironmentVariableIsSet("OSM_LABEL_FIXED");

    // 前两帧含字体首次加载，不计入；取后续帧的最小值作为稳态耗时。
    // 再跑一遍关掉标注的，差值就是标注这一遍的真实开销。
    app::MapRenderFrame frame;
    qint64 steady = 0;
    for (int pass = 0; pass < 6; ++pass) {
        frame = app::renderMapFrame(request);
        if (pass >= 2)
            steady = steady > 0 ? std::min(steady, frame.elapsedNanoseconds) : frame.elapsedNanoseconds;
    }
    app::MapRenderRequest bare = request;
    bare.labelOptions.enabled = false;
    qint64 bareSteady = 0;
    for (int pass = 0; pass < 6; ++pass) {
        const auto plain = app::renderMapFrame(bare);
        if (pass >= 2)
            bareSteady = bareSteady > 0 ? std::min(bareSteady, plain.elapsedNanoseconds)
                                        : plain.elapsedNanoseconds;
    }
    qInfo() << "placed" << frame.placed.size() << "candidates" << frame.labelCandidates
            << "scale" << frame.labelScale
            << "image" << frame.image.size() << "dpr" << frame.image.devicePixelRatio()
            << "total-ms" << steady / 1000000.0 << "geometry-ms" << bareSteady / 1000000.0
            << "label-ms" << (steady - bareSteady) / 1000000.0;
    if (!frame.image.save(output)) {
        qWarning() << "save failed" << output;
        return 1;
    }
    return 0;
}
