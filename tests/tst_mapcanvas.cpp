#include "browser/browserdrag.h"

#include "mapscene.h"
#include "mapscale.h"
#include "algo/stats/osmstats.h"
#include "parseworker.h"
#include "ui/widgets/mapcanvaswidget.h"
#include "ui/thememanager.h"
#include "ui/docks/featureinfodock.h"
#include <QDir>
#include <QApplication>
#include <QContextMenuEvent>
#include <QDropEvent>
#include <QFileInfo>
#include <QImage>
#include <QLabel>
#include <QListWidget>
#include <QMimeData>
#include <QMouseEvent>
#include <QSignalSpy>
#include <QTableWidget>
#include <QTreeWidget>
#include <QUrl>
#include <QWheelEvent>
#include <QtTest>

#include <memory>

namespace {

// QApplication::notify() 会把 Drop 事件转发给 QDragManager 的 currentTarget；
// 离屏测试没有真实拖拽循环，currentTarget 为空，sendEvent() 到不了控件。
// 这里暴露 protected 的 dropEvent()，直接验证拖放载荷的分发逻辑。
class DropCanvas : public app::MapCanvasWidget
{
public:
    using app::MapCanvasWidget::dropEvent;
};

} // namespace

class TstMapCanvas : public QObject {
    Q_OBJECT
private slots:
    void geographicScaleAndSmallNodes();
    void pickNodesWaysAndInspector();
    void pickVisibleLayersAndPolygonHoles();
    void zoomToolsAndSelectDoesNotPan();
    void parallelGeometryAndFusedStatistics();
    void geometryAndMissingReferences();
    void multipolygonHoleAndReversedMembers();
    void cancellation();
    void renderingLayersAndClear();
    void dragAndZoom();
    void parsedFileProducesMapAndSummary();
    void spatialIndexAndDetailLevels();
    void indexedQueriesPreservePainterOrder();
    void rendererCancelsObsoleteFrames();
    void layerStyleAppliesToRender();
    void transparentLineBatchMatchesOriginalComposition();
    void rapidInteractionKeepsLatestView();
    void overviewAcrossGreenwichAndLayerMasks();
    void comparisonOverviewKeepsBothVersionColors();
    void largeScenePublishesOverviewBeforeDetail();
    void browserFileDropSignalsPath();
    void contextMenuPicksUnderCursor();
    void draftPreviewPersistsUntilApplied();
    void blankClickReportsEmptySelection();
    void focusOnBoundsCentersFeatureAndScales();
};

void TstMapCanvas::geographicScaleAndSmallNodes()
{
    // One equatorial degree is about 111.2 km. At 60 degrees north its
    // east-west ground distance halves; increasing zoom halves degrees/pixel.
    const auto equator = app::mapScale(.001, 0, 140);
    QCOMPARE(equator.meters, 10000.0);
    QVERIFY(std::abs(equator.pixels - 89.932) < .01);
    const auto north = app::mapScale(.001, 60, 140);
    QCOMPARE(north.meters, 5000.0);
    QVERIFY(std::abs(north.pixels - equator.pixels) < .001);
    const auto zoomed = app::mapScale(.0005, 0, 140);
    QCOMPARE(zoomed.meters, 5000.0);
    QVERIFY(std::abs(zoomed.pixels - equator.pixels) < .001);
    QCOMPARE(app::mapScale(0, 0, 140).pixels, 0.0);
    QCOMPARE(app::mapScale(.001, 90, 140).pixels, 0.0);
    const auto close = app::mapScale(.00000001, 30, 100);
    QVERIFY(close.meters > 0 && close.meters < 1);
    QVERIFY(close.pixels > 0 && close.pixels <= 100);

    osm::OsmData data;
    data.addNode({1, 0, 0, {}});
    data.finalizeBounds();
    app::MapRenderRequest request;
    request.scene = app::buildMapScene(data);
    request.size = QSize(100, 100);
    request.layers = 1;
    for (double dpi : {1.0, 2.0}) {
        request.devicePixelRatio = dpi;
        for (double zoom : {8.0, 128.0}) {
            request.zoom = zoom;
            request.transform = QTransform(zoom, 0, 0, -zoom, 50, 50);
            const auto image = app::renderMapFrame(request).image;
            QVERIFY(!image.isNull());
            QVERIFY(image.pixelColor(int(50 * dpi), int(50 * dpi)).alpha() > 0);
            // A zoomed node must remain a small symbol in logical pixels.
            QVERIFY(image.pixelColor(int(52 * dpi), int(50 * dpi)).alpha() == 0);
            QVERIFY(image.pixelColor(int(50 * dpi), int(52 * dpi)).alpha() == 0);
        }
    }
}

static osm::OsmData sample()
{
    osm::OsmData data;
    data.addNode({1, 0, 0, {}});
    data.addNode({2, 0, 1, {}});
    data.addNode({3, 1, 1, {}});
    data.addNode({4, 1, 0, {}});
    data.addWay({10, {1, 2, 3, 4, 1}, {{"building", "yes"}}});
    data.finalizeBounds();
    return data;
}

void TstMapCanvas::geometryAndMissingReferences()
{
    auto data = sample();
    data.addWay({11, {1, 2, 999, 3, 4}, {{"highway", "primary"}}});
    auto scene = app::buildMapScene(data);
    QVERIFY(scene);
    QCOMPARE(scene->points.size(), 4);
    QVERIFY(scene->bounds.valid);
    QCOMPARE(scene->features.size(), 2);
    QVERIFY(scene->features[0].area);
    const auto &road = scene->features[1].path;
    QCOMPARE(road.elementCount(), 4);
    QCOMPARE(road.elementAt(2).type, QPainterPath::MoveToElement);
    // An incomplete building must never fill across absent references.
    data.ways[10].nodeIds = {1, 2, 999, 4, 1};
    scene = app::buildMapScene(data);
    QCOMPARE(scene->features.size(), 1);
}

void TstMapCanvas::multipolygonHoleAndReversedMembers()
{
    auto data = sample();
    data.ways.clear();
    data.addNode({5, .25, .25, {}});
    data.addNode({6, .25, .75, {}});
    data.addNode({7, .75, .75, {}});
    data.addNode({8, .75, .25, {}});
    data.addWay({10, {1, 2, 3}, {}});
    data.addWay({11, {1, 4, 3}, {}}); // reversed to join the first way
    data.addWay({12, {5, 6, 7, 8, 5}, {}});
    osm::Relation relation;
    relation.id = 20;
    relation.tags = {{"type", "multipolygon"}, {"natural", "water"}};
    relation.members = {{osm::RelationMember::Type::Way, 10, "outer"},
                        {osm::RelationMember::Type::Way, 11, "outer"},
                        {osm::RelationMember::Type::Way, 12, "inner"}};
    data.addRelation(relation);
    const auto scene = app::buildMapScene(data);
    const auto &lake = scene->features.first();
    QCOMPARE(lake.layer, 2);
    QVERIFY(lake.area);
    QVERIFY(lake.path.contains(QPointF(.1, .1)));
    QVERIFY(!lake.path.contains(QPointF(.5, .5)));
}

void TstMapCanvas::cancellation()
{
    std::atomic_bool cancel{true};
    QVERIFY(!app::buildMapScene(sample(), &cancel));
}

void TstMapCanvas::parsedFileProducesMapAndSummary()
{
    ParseWorker worker;
    worker.setSourceFile(QString::fromUtf8(SAMPLE_OSM_PATH));
    bool finished = false;
    QString error;
    connect(&worker, &ParseWorker::failed, this, [&](const QString &message) { error = message; });
    connect(&worker, &ParseWorker::finished, this,
            [&](std::shared_ptr<osm::OsmData> data, std::shared_ptr<const app::MapScene> scene,
                double, qint64) {
        finished = true;
        QVERIFY(data->summaryOnly);
        QVERIFY(data->nodes.isEmpty());
        QCOMPARE(data->summaryNodeCount, 4);
        QCOMPARE(data->summaryWayCount, 1);
        QVERIFY(!scene->features.isEmpty());
        QCOMPARE(scene->points.size(), 4);
        QVERIFY(scene->bounds.valid);
    }, Qt::QueuedConnection);
    worker.run();
    QVERIFY2(error.isEmpty(), qPrintable(error));
    QTRY_VERIFY(finished);
}

static QImage render(app::MapCanvasWidget &canvas)
{
    QImage image(canvas.size(), QImage::Format_ARGB32_Premultiplied);
    image.fill(Qt::transparent);
    canvas.render(&image);
    return image;
}

void TstMapCanvas::renderingLayersAndClear()
{
    app::ThemeManager::instance().setMode(app::ThemeMode::Light);
    app::MapCanvasWidget canvas;
    canvas.resize(800, 600);
    auto scene = app::buildMapScene(sample());
    canvas.setMapScene(scene);
    canvas.setBounds(scene->bounds);
    canvas.setDataSummary(true, 4, 1, 0);
    canvas.setLayerVisible(app::MapCanvasWidget::NodeLayer, false);
    render(canvas);
    QTRY_VERIFY(!canvas.isMapRendering());
    const auto withBuilding = render(canvas);
    canvas.setLayerVisible(app::MapCanvasWidget::WayLayer, false);
    render(canvas);
    QTRY_VERIFY(!canvas.isMapRendering());
    const auto withoutBuilding = render(canvas);
    QVERIFY(withBuilding.pixelColor(400, 300) != withoutBuilding.pixelColor(400, 300));
    canvas.setMapScene({});
    canvas.setLayerVisible(app::MapCanvasWidget::WayLayer, true);
    QCOMPARE(render(canvas), withoutBuilding);
}

void TstMapCanvas::spatialIndexAndDetailLevels()
{
    app::MapScene scene;
    scene.bounds = {true, 0, 0, 100, 100};
    for (int y = 0; y < 100; ++y)
        for (int x = 0; x < 100; ++x) {
            app::MapFeature feature;
            feature.path.moveTo(x, y);
            feature.path.lineTo(x + .5, y); // zero-height bounds must be indexed
            feature.bounds = feature.path.boundingRect();
            scene.features.append(feature);
            scene.points.append(QPointF(x, y));
        }
    app::MapFeature longRoad;
    longRoad.path.moveTo(0, 50);
    for (int i = 1; i <= 10000; ++i)
        longRoad.path.lineTo(i / 100.0, 50);
    longRoad.bounds = longRoad.path.boundingRect();
    scene.features.append(longRoad);
    QVERIFY(app::prepareMapScene(scene));
    QVERIFY(scene.features.last().overviewPaths[0].elementCount() < 3000);
    QCOMPARE(scene.features.last().path.elementCount(), 10001);
    const QRectF viewport(40, 40, 2, 2);
    const auto features = scene.queryFeatures(viewport);
    const auto points = scene.queryPoints(viewport);
    QVERIFY(features.size() < scene.features.size() / 20);
    QVERIFY(points.size() < scene.points.size() / 20);
    // Every intersecting feature must be among the candidates, including lines
    // lying exactly on a grid boundary and the long-road shared list.
    for (int i = 0; i < scene.features.size(); ++i) {
        const auto &b = scene.features[i].bounds;
        if (b.left() <= viewport.right() && b.right() >= viewport.left()
            && b.top() <= viewport.bottom() && b.bottom() >= viewport.top())
            QVERIFY(features.contains(i));
    }
    QVERIFY(scene.queryFeatures(QRectF(200, 200, 1, 1)).isEmpty());
    QVERIFY(scene.queryPoints(QRectF(200, 200, 1, 1)).isEmpty());
}

void TstMapCanvas::rendererCancelsObsoleteFrames()
{
    app::MapRenderRequest request;
    request.scene = app::buildMapScene(sample());
    request.size = QSize(300, 300);
    request.transform = QTransform(200, 0, 0, -200, 50, 250);
    request.latestRevision = std::make_shared<std::atomic<quint64>>(2);
    request.revision = 1;
    QVERIFY(app::renderMapFrame(request).image.isNull());
    request.revision = 2;
    const auto frame = app::renderMapFrame(request);
    QVERIFY(!frame.image.isNull());
    QCOMPARE(frame.image.size(), request.size);
    QCOMPARE(frame.revision, quint64(2));
    QVERIFY(frame.image.pixelColor(150, 150).alpha() > 0);
    request.devicePixelRatio = 2;
    const auto highDpi = app::renderMapFrame(request);
    QCOMPARE(highDpi.image.size(), QSize(600, 600));
    QCOMPARE(highDpi.image.devicePixelRatio(), 2.0);
}

void TstMapCanvas::layerStyleAppliesToRender()
{
    // 符号系统最终要落在像素上：填写一个建筑面，逐项验证「改颜色、关类别、
    // 单一符号、整层透明、缩放范围」是否真的改变了绘制结果。
    auto scene = std::make_shared<app::MapScene>();
    scene->bounds = {true, 0, 0, 1, 1};
    app::MapFeature building;
    building.style = app::MapFeature::Building;
    building.area = true;
    building.path.addRect(QRectF(0.2, 0.2, 0.6, 0.6));
    building.bounds = building.path.boundingRect();
    scene->features.append(building);
    QVERIFY(app::prepareMapScene(*scene));

    app::MapSceneLayer layer;
    layer.id = QStringLiteral("styled");
    layer.scene = scene;
    layer.elements = 7;

    app::MapRenderRequest request;
    request.fileLayers = { layer };
    request.size = QSize(200, 200);
    request.transform = QTransform(200, 0, 0, -200, 0, 200);
    const QPoint probe(100, 100);

    // 没有样式：沿用改版前的建筑填充色
    QCOMPARE(app::renderMapFrame(request).image.pixelColor(probe), QColor("#d9c5b6"));

    app::LayerStyle style = app::defaultLayerStyle(false);
    style.customized = true;
    const int buildingIndex = int(app::MapFeature::Building);
    style.categories[size_t(buildingIndex)].fill = QColor("#ff0000");
    layer.style = app::makeStylePtr(style);
    request.fileLayers = { layer };
    QCOMPARE(app::renderMapFrame(request).image.pixelColor(probe), QColor("#ff0000"));

    // 关掉该类别 → 这块几何不再出现
    style.categories[size_t(buildingIndex)].visible = false;
    layer.style = app::makeStylePtr(style);
    request.fileLayers = { layer };
    QCOMPARE(app::renderMapFrame(request).image.pixelColor(probe).alpha(), 0);

    // 单一符号：所有类别统一用 single（此处绿色填充）
    style.categories[size_t(buildingIndex)].visible = true;
    style.mode = app::SymbolMode::Single;
    style.single.filled = true;
    style.single.fill = QColor("#00ff00");
    style.single.stroke = QColor("#00ff00");
    layer.style = app::makeStylePtr(style);
    request.fileLayers = { layer };
    QCOMPARE(app::renderMapFrame(request).image.pixelColor(probe), QColor("#00ff00"));

    // 整层透明 → 什么都不画
    style.opacity = 0.0;
    layer.style = app::makeStylePtr(style);
    request.fileLayers = { layer };
    QCOMPARE(app::renderMapFrame(request).image.pixelColor(probe).alpha(), 0);

    // 缩放范围之外 → 隐藏；范围内 → 恢复
    style.opacity = 1.0;
    style.minZoom = 5.0;
    layer.style = app::makeStylePtr(style);
    request.fileLayers = { layer };
    request.zoom = 1.0;
    QCOMPARE(app::renderMapFrame(request).image.pixelColor(probe).alpha(), 0);
    request.zoom = 8.0;
    QCOMPARE(app::renderMapFrame(request).image.pixelColor(probe), QColor("#00ff00"));
}

void TstMapCanvas::transparentLineBatchMatchesOriginalComposition()
{
    auto scene = std::make_shared<app::MapScene>();
    scene->bounds = {true, 0, 0, 1, 1};
    QPainterPath combined;
    for (int i = 0; i < 200; ++i) {
        app::MapFeature line;
        line.style = app::MapFeature::Road;
        line.path.moveTo(.1, .5 + (i % 5) * .001);
        line.path.lineTo(.9, .5);
        line.bounds = line.path.boundingRect();
        combined.addPath(line.path);
        scene->features.append(std::move(line));
    }
    QVERIFY(app::prepareMapScene(*scene));
    auto style = app::defaultLayerStyle(false);
    style.customized = true;
    style.opacity = .5;
    const auto &symbol = style.symbol(int(app::MapFeature::Road));
    QColor color = symbol.stroke;
    color.setAlphaF(color.alphaF() * symbol.opacity * style.opacity);
    QPen pen(color, symbol.width, symbol.lineStyle, Qt::RoundCap, Qt::RoundJoin);
    pen.setCosmetic(true);
    app::MapRenderRequest request;
    request.fileLayers = {{"roads", scene, 2, app::makeStylePtr(style)}};
    request.size = QSize(200, 200);
    request.transform = QTransform(200, 0, 0, -200, 0, 200);
    request.labelOptions.enabled = false;
    QImage reference(request.size, QImage::Format_ARGB32_Premultiplied);
    reference.fill(Qt::transparent);
    QPainter painter(&reference);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setWorldTransform(request.transform);
    painter.setPen(pen);
    painter.setBrush(Qt::NoBrush);
    painter.drawPath(combined);
    painter.end();
    QCOMPARE(app::renderMapFrame(request).image, reference);
}

void TstMapCanvas::overviewAcrossGreenwichAndLayerMasks()
{
    auto scene = std::make_shared<app::MapScene>();
    scene->bounds = {true, 51, -1, 52, 1};
    app::MapFeature road;
    road.style = app::MapFeature::MajorRoad;
    road.path.moveTo(-.5, 51.5);
    road.path.lineTo(.5, 51.5);
    road.bounds = road.path.boundingRect();
    scene->features.append(road);
    QVERIFY(app::prepareMapScene(*scene));
    QCOMPARE(scene->queryFeatures(QRectF(-1, 51, 2, 1)).size(), 1);
    app::MapRenderRequest request;
    request.scene = scene;
    request.size = QSize(400, 300);
    request.transform = QTransform(150, 0, 0, -200, 200, 10500);
    const auto overview = app::renderMapOverview(request);
    QVERIFY(!overview.complete);
    QVERIFY(overview.image.pixelColor(200, 200).alpha() > 0);
    request.layers = 1; // only nodes: a road must not leak into this layer
    QCOMPARE(app::renderMapOverview(request).image.pixelColor(200, 200).alpha(), 0);
    request.latestRevision = std::make_shared<std::atomic<quint64>>(2);
    request.revision = 1;
    QVERIFY(app::renderMapOverview(request).image.isNull());
}

void TstMapCanvas::comparisonOverviewKeepsBothVersionColors()
{
    using Version = app::MapSceneLayer::Version;
    const QColor blue("#3366cc"), orange("#cc6600");
    const auto layer = [&](Version version, const QColor &ink, double exclusiveY) {
        auto scene = std::make_shared<app::MapScene>();
        scene->bounds = {true, 0, 0, 100, 180};
        app::MapFeature road;
        road.path.moveTo(10, 16);
        road.path.lineTo(170, 16);
        road.path.moveTo(26, 30);
        road.path.lineTo(26, 88);
        road.path.moveTo(55, exclusiveY);
        road.path.lineTo(145, exclusiveY);
        road.bounds = road.path.boundingRect();
        scene->features.fill(road, 16001);

        auto style = std::make_shared<app::LayerStyle>();
        style->customized = true;
        style->mode = app::SymbolMode::Single;
        style->single.stroke = ink;
        return app::MapSceneLayer{QString(), scene, 2, style, 0, version};
    };
    const auto before = layer(Version::Before, blue, 46);
    const auto after = layer(Version::After, orange, 66);
    app::MapRenderRequest request;
    request.size = QSize(180, 100);
    request.adaptiveDetail = true;

    for (const double ratio : {1.0, 2.0}) {
        request.devicePixelRatio = ratio;
        request.fileLayers = {before};
        const auto oldImage = app::renderMapOverview(request).image;
        request.fileLayers = {after};
        const auto newImage = app::renderMapOverview(request).image;
        request.fileLayers = {after, before};
        const auto overlay = app::renderMapOverview(request).image;
        QVERIFY(!overlay.isNull());
        QCOMPARE(oldImage.size(), overlay.size());
        QCOMPARE(newImage.size(), overlay.size());

        std::array<int, 2> bluePixels{}, orangePixels{};
        for (int y = 0; y < overlay.height(); ++y) {
            for (int x = 0; x < overlay.width(); ++x) {
                const auto previous = oldImage.pixel(x, y);
                const auto revised = newImage.pixel(x, y);
                const auto combined = overlay.pixel(x, y);
                if (qAlpha(previous) && qAlpha(revised)) {
                    QVERIFY(combined == blue.rgb() || combined == orange.rgb());
                    const int orientation = y < 24 * ratio ? 0 : 1;
                    if (combined == blue.rgb())
                        ++bluePixels[orientation];
                    else
                        ++orangePixels[orientation];
                } else {
                    QCOMPARE(combined, qAlpha(previous) ? previous : revised);
                }
            }
        }
        for (const int orientation : {0, 1}) {
            QVERIFY(bluePixels[orientation] > 0);
            QVERIFY(orangePixels[orientation] > 0);
        }
    }
}

void TstMapCanvas::largeScenePublishesOverviewBeforeDetail()
{
    auto scene = std::make_shared<app::MapScene>();
    scene->bounds = {true, 0, 0, 1, 1};
    app::MapFeature road;
    road.style = app::MapFeature::MajorRoad;
    road.path.moveTo(.25, .5);
    road.path.lineTo(.75, .5);
    road.bounds = road.path.boundingRect();
    scene->features.append(road);
    road.layer = 2; // hidden relation features still exercise a large scene
    for (int i = 0; i < 21000; ++i)
        scene->features.append(road);
    QVERIFY(app::prepareMapScene(*scene));
    app::MapRenderRequest request;
    request.scene = scene;
    request.layers = 2;
    request.size = QSize(300, 300);
    request.transform = QTransform(200, 0, 0, -200, 50, 250);
    QVector<app::MapRenderFrame> frames;
    app::MapRenderWorker worker;
    connect(&worker, &app::MapRenderWorker::rendered, this,
            [&](app::MapRenderFrame frame) { frames.append(std::move(frame)); });
    worker.render(request);
    QVERIFY(frames.size() >= 2);
    QVERIFY(!frames.first().complete);
    QVERIFY(frames.last().complete);
    QVERIFY(frames.first().image.pixelColor(150, 150).alpha() > 0);
    QVERIFY(frames.last().image.pixelColor(150, 150).alpha() > 0);
    frames.clear();
    request.needsOverview = false;
    worker.render(request);
    QCOMPARE(frames.size(), 1);
    QVERIFY(frames.first().complete);
}

void TstMapCanvas::indexedQueriesPreservePainterOrder()
{
    app::MapScene scene;
    scene.bounds = {true, 0, 0, 64, 64};
    for (int i = 0; i < 2000; ++i) {
        app::MapFeature feature;
        feature.id = i + 1;
        feature.style = app::MapFeature::Road;
        feature.tags = {{"highway", "residential"}, {"name", QString::number(i)}};
        const QPointF start((i * 17) % 61, (i * 29) % 61);
        feature.path.moveTo(start);
        feature.path.lineTo(i % 13 == 0 ? QPointF(64, 64)
                                      : start + QPointF(i % 4, i % 7));
        feature.bounds = feature.path.boundingRect();
        scene.features.append(std::move(feature));
    }
    QVERIFY(app::prepareMapScene(scene));
    QVERIFY(!scene.largeFeatures.isEmpty());
    QVERIFY(!scene.labels.isEmpty());
    // Independent reference: expand the grid then sort/unique, as a conservative
    // spatial query must include boundary cells, large shapes and zero-area lines.
    const auto expected = [&](const auto &grid, const auto &large, const QRectF &view) {
        QVector<int> ids = large;
        const auto cells = app::MapScene::cellsFor(scene.bounds, view);
        for (int y = cells.top(); y <= cells.bottom(); ++y)
            for (int x = cells.left(); x <= cells.right(); ++x)
                ids += grid[y * app::MapScene::GridSize + x];
        std::sort(ids.begin(), ids.end());
        ids.erase(std::unique(ids.begin(), ids.end()), ids.end());
        return ids;
    };
    for (int i = 0; i < 32; ++i) {
        const QRectF view(i, i / 2.0, 63 - i, 48 - i);
        QCOMPARE(scene.queryFeatures(view), expected(scene.featureCells, scene.largeFeatures, view));
        QCOMPARE(scene.queryLabels(view), expected(scene.labelCells, scene.labelLarge, view));
    }
    QCOMPARE(scene.queryFeatures(QRectF(0, 0, 64, 64)).size(), scene.features.size());
    QVERIFY(scene.queryFeatures(QRectF(70, 70, 1, 1)).isEmpty());
    QVERIFY(scene.queryLabels(QRectF(70, 70, 1, 1)).isEmpty());
}

void TstMapCanvas::rapidInteractionKeepsLatestView()
{
    app::MapCanvasWidget canvas;
    canvas.resize(800, 600);
    const auto scene = app::buildMapScene(sample());
    canvas.setMapScene(scene);
    canvas.setBounds(scene->bounds);
    canvas.setDataSummary(true, 4, 1, 0);
    QSignalSpy requests(&canvas, &app::MapCanvasWidget::renderRequested);
    QSignalSpy ready(&canvas, &app::MapCanvasWidget::mapFrameReady);
    // A burst only schedules the final view. None of the paint calls rasterizes
    // geometry or starts one worker job per mouse event.
    for (int i = 0; i < 20; ++i) {
        canvas.zoomIn();
        render(canvas);
    }
    QCOMPARE(requests.size(), 0);
    QTRY_VERIFY(!canvas.isMapRendering());
    QCOMPARE(requests.size(), 1);
    QCOMPARE(ready.size(), 1);
    // Queue a render then switch files; an old result must never repopulate it.
    canvas.zoomOut();
    render(canvas);
    canvas.setMapScene({});
    canvas.clearBounds();
    QTest::qWait(100);
    QCOMPARE(ready.size(), 1);
    QVERIFY(!canvas.isMapRendering());
}

void TstMapCanvas::dragAndZoom()
{
    app::MapCanvasWidget canvas;
    canvas.resize(800, 600);
    canvas.setBounds(sample().bounds);
    QSignalSpy cursor(&canvas, &app::MapCanvasWidget::cursorMoved);
    auto move = [&](const QPointF &position, Qt::MouseButtons buttons = Qt::NoButton) {
        QMouseEvent event(QEvent::MouseMove, position, position, Qt::NoButton,
                          buttons, Qt::NoModifier);
        QApplication::sendEvent(&canvas, &event);
    };
    move(QPointF(400, 300));
    QVERIFY(!cursor.isEmpty());
    const double before = cursor.last()[0].toDouble();
    canvas.setTool(app::MapCanvasWidget::Tool::Pan);
    QTest::mousePress(&canvas, Qt::LeftButton, Qt::NoModifier, QPoint(400, 300));
    move(QPointF(480, 300), Qt::LeftButton);
    QTest::mouseRelease(&canvas, Qt::LeftButton, Qt::NoModifier, QPoint(480, 300));
    move(QPointF(400, 300));
    QVERIFY(cursor.last()[0].toDouble() < before);
    canvas.zoomIn();
    QVERIFY(canvas.zoom() > 1);
    canvas.fitToBounds();
    QCOMPARE(canvas.zoom(), 1.0);
    const QPointF anchor(300, 220);
    move(anchor);
    const double anchorLon = cursor.last()[0].toDouble();
    const double anchorLat = cursor.last()[1].toDouble();
    QWheelEvent wheel(anchor, anchor, QPoint(), QPoint(0, 120), Qt::NoButton,
                      Qt::NoModifier, Qt::NoScrollPhase, false);
    QApplication::sendEvent(&canvas, &wheel);
    move(anchor);
    QVERIFY(qAbs(cursor.last()[0].toDouble() - anchorLon) < 1e-9);
    QVERIFY(qAbs(cursor.last()[1].toDouble() - anchorLat) < 1e-9);
}


void TstMapCanvas::pickNodesWaysAndInspector()
{
    osm::OsmData data;
    data.addNode({1, 0, -.6, {}});
    data.addNode({2, 0, .6, {}});
    data.addNode({3, 0, 0, {{"name", "中心点"}}});
    data.addWay({10, {1, 2}, {{"highway", "primary"}, {"name", "测试路"}}});
    const auto scene = app::buildMapScene(data);
    app::MapCanvasWidget canvas;
    canvas.resize(800, 600);
    canvas.setMapLayers({{"test.osm", scene, 7}});
    canvas.setBounds({true, -1, -1, 1, 1});
    app::FeatureInfoDock inspector(&canvas);
    canvas.show();
    QTest::mouseClick(&canvas, Qt::LeftButton, Qt::NoModifier, QPoint(400, 300));
    QCOMPARE(canvas.selectedElement().layer, 0);
    QCOMPARE(canvas.selectedElement().id(), qint64(3));
    QCOMPARE(canvas.selectedElement().tags().first().value, QString("中心点"));
    QCOMPARE(canvas.selectionCandidates().size(), 2);
    auto *pick = canvas.findChild<QWidget *>("MapPickPreview");
    auto *title = canvas.findChild<QLabel *>("MapPickTitle");
    auto *list = canvas.findChild<QListWidget *>("MapPickCandidates");
    QVERIFY(pick && pick->isVisible() && title && list);
    QCOMPARE(title->text(), QString("中心点"));
    QCOMPARE(list->count(), 2);
    QTest::keyClick(&canvas, Qt::Key_Down);
    QCOMPARE(canvas.selectedElement().id(), qint64(10));
    QCOMPARE(title->text(), QString("测试路"));
    QTest::keyClick(&canvas, Qt::Key_Up);
    QCOMPARE(canvas.selectedElement().id(), qint64(3));
    auto *tree = inspector.findChild<QTreeWidget *>("PickedFeatures");
    auto *details = inspector.findChild<QTableWidget *>("PickedFeatureDetails");
    QVERIFY(tree && details);
    QTRY_COMPARE(tree->topLevelItemCount(), 2);
    tree->setCurrentItem(tree->topLevelItem(1)); // exercises queued tree refresh
    QTRY_COMPARE(canvas.selectedElement().layer, 1);
    QTRY_COMPARE(tree->currentItem()->text(1), QString("10"));
    QCOMPARE(canvas.selectedElement().id(), qint64(10));
    QTRY_COMPARE(details->item(2, 1)->text(), QString("10"));
    bool foundName = false;
    for (int i = 0; i < details->rowCount(); ++i)
        if (details->item(i, 0)->text() == "name") {
            QCOMPARE(details->item(i, 1)->text(), QString("测试路")); foundName = true;
        }
    QVERIFY(foundName);
    QTest::keyClick(&canvas, Qt::Key_Escape);
    QVERIFY(!canvas.selectedElement().valid());
    QVERIFY(!pick->isVisible());
    QTRY_COMPARE(tree->topLevelItemCount(), 0);
    QTest::mouseClick(&canvas, Qt::LeftButton, Qt::NoModifier, QPoint(470, 304));
    QCOMPARE(canvas.selectedElement().id(), qint64(10)); // pixel tolerance off line
    QTest::mouseClick(&canvas, Qt::LeftButton, Qt::NoModifier, QPoint(470, 325));
    QVERIFY(!canvas.selectedElement().valid());
}

void TstMapCanvas::pickVisibleLayersAndPolygonHoles()
{
    auto data = sample();
    const auto sceneA = app::buildMapScene(data);
    data.ways[10].tags = {{"natural", "water"}};
    const auto sceneB = app::buildMapScene(data);
    app::MapCanvasWidget canvas;
    canvas.resize(800, 600);
    canvas.setBounds({true, -1, -1, 1, 1});
    canvas.setMapLayers({{"a.osm", sceneA, 2}, {"b.osm", sceneB, 2}});
    QTest::mouseClick(&canvas, Qt::LeftButton, Qt::NoModifier, QPoint(500, 200));
    QCOMPARE(canvas.selectionCandidates().size(), 2);
    QCOMPARE(canvas.selectedElement().fileId, QString("b.osm"));
    canvas.setMapLayers({{"a.osm", sceneA, 2}});
    QVERIFY(!canvas.selectedElement().valid());
    QTest::mouseClick(&canvas, Qt::LeftButton, Qt::NoModifier, QPoint(500, 200));
    QCOMPARE(canvas.selectedElement().fileId, QString("a.osm"));
    canvas.setMapLayers({{"a.osm", sceneA, 1}});
    QTest::mouseClick(&canvas, Qt::LeftButton, Qt::NoModifier, QPoint(500, 200));
    QVERIFY(!canvas.selectedElement().valid()); // hidden way cannot be picked
    auto holeScene = std::make_shared<app::MapScene>();
    holeScene->bounds = {true, -1, -1, 1, 1};
    app::MapFeature feature;
    feature.id = 20; feature.layer = 2; feature.area = true;
    feature.path.setFillRule(Qt::OddEvenFill);
    feature.path.addRect(QRectF(-.8, -.8, 1.6, 1.6));
    feature.path.addRect(QRectF(-.3, -.3, .6, .6));
    feature.bounds = feature.path.boundingRect();
    holeScene->features.append(feature);
    QVERIFY(app::prepareMapScene(*holeScene));
    canvas.setMapLayers({{"lake.osm", holeScene, 4}});
    QTest::mouseClick(&canvas, Qt::LeftButton, Qt::NoModifier, QPoint(400, 300));
    QVERIFY(!canvas.selectedElement().valid()); // hole is not filled/pickable
    QTest::mouseClick(&canvas, Qt::LeftButton, Qt::NoModifier, QPoint(550, 300));
    QCOMPARE(canvas.selectedElement().layer, 2);
    QCOMPARE(canvas.selectedElement().id(), qint64(20));
    canvas.setMapLayers({});
    QVERIFY(!canvas.selectedElement().valid());
}

void TstMapCanvas::zoomToolsAndSelectDoesNotPan()
{
    app::MapCanvasWidget canvas;
    canvas.resize(800, 600);
    canvas.setBounds({true, -1, -1, 1, 1});
    QSignalSpy cursor(&canvas, &app::MapCanvasWidget::cursorMoved);
    const auto move = [&](QPointF pos, Qt::MouseButtons buttons = Qt::NoButton) {
        QMouseEvent event(QEvent::MouseMove, pos, pos, Qt::NoButton, buttons, Qt::NoModifier);
        QApplication::sendEvent(&canvas, &event);
    };
    QTest::mousePress(&canvas, Qt::LeftButton, Qt::NoModifier, QPoint(400, 300));
    move({480, 300}, Qt::LeftButton);
    QTest::mouseRelease(&canvas, Qt::LeftButton, Qt::NoModifier, QPoint(480, 300));
    move({400, 300}); QCOMPARE(cursor.last()[0].toDouble(), 0.0); // arrow does not pan
    canvas.setTool(app::MapCanvasWidget::Tool::Pan);
    QCOMPARE(canvas.cursor().shape(), Qt::OpenHandCursor);
    QTest::mousePress(&canvas, Qt::LeftButton, Qt::NoModifier, QPoint(400, 300));
    QCOMPARE(canvas.cursor().shape(), Qt::ClosedHandCursor);
    move({480, 300}, Qt::LeftButton);
    QTest::mouseRelease(&canvas, Qt::LeftButton, Qt::NoModifier, QPoint(480, 300));
    QCOMPARE(canvas.cursor().shape(), Qt::OpenHandCursor);
    move({400, 300}); QVERIFY(cursor.last()[0].toDouble() < 0);
    canvas.fitToBounds();
    const QPoint anchor(300, 220);
    move(anchor); const auto lon = cursor.last()[0].toDouble(); const auto lat = cursor.last()[1].toDouble();
    canvas.setTool(app::MapCanvasWidget::Tool::ZoomIn);
    QTest::mouseClick(&canvas, Qt::LeftButton, Qt::NoModifier, anchor);
    QCOMPARE(canvas.zoom(), 2.0);
    move(anchor); QVERIFY(qAbs(cursor.last()[0].toDouble() - lon) < 1e-9);
    QVERIFY(qAbs(cursor.last()[1].toDouble() - lat) < 1e-9);
    canvas.setTool(app::MapCanvasWidget::Tool::ZoomOut);
    QTest::mouseClick(&canvas, Qt::LeftButton, Qt::NoModifier, anchor);
    QCOMPARE(canvas.zoom(), 1.0);
    canvas.setTool(app::MapCanvasWidget::Tool::ZoomIn);
    QTest::mousePress(&canvas, Qt::LeftButton, Qt::NoModifier, QPoint(300, 200));
    move({500, 400}, Qt::LeftButton);
    QTest::mouseRelease(&canvas, Qt::LeftButton, Qt::NoModifier, QPoint(500, 400));
    QCOMPARE(canvas.zoom(), 3.0);
    move({400, 300}); QVERIFY(qAbs(cursor.last()[0].toDouble()) < 1e-9);
    // Zoom-out must draw the same rubber band, including reverse drags.
    canvas.setTool(app::MapCanvasWidget::Tool::ZoomOut);
    const auto beforeBox = canvas.grab().toImage();
    QTest::mousePress(&canvas, Qt::LeftButton, Qt::NoModifier, QPoint(500, 400));
    move({300, 200}, Qt::LeftButton);
    const auto duringBox = canvas.grab().toImage();
    // 橡皮筋是 1px 虚线，单点取样可能落在虚线空隙上；而且 grab() 出来的是设备
    // 像素图（高 DPI 下被放大），逻辑坐标不能直接当像素下标用。这里换算比例后
    // 扫整条上边框，只要有一个像素变了就说明框画出来了。
    const double scale = beforeBox.width() > 0
                             ? double(beforeBox.width()) / canvas.width()
                             : 1.0;
    const auto bandChanged = [&]() {
        for (int x = 300; x <= 500; ++x) {
            for (int dy = -2; dy <= 2; ++dy) {
                const int px = qRound(x * scale);
                const int py = qRound(200 * scale) + dy;
                if (px < 0 || py < 0 || px >= beforeBox.width() || py >= beforeBox.height())
                    continue;
                if (beforeBox.pixelColor(px, py) != duringBox.pixelColor(px, py))
                    return true;
            }
        }
        return false;
    };
    QVERIFY2(bandChanged(), "缩放框必须画出来");
    QTest::mouseRelease(&canvas, Qt::LeftButton, Qt::NoModifier, QPoint(300, 200));
    QCOMPARE(canvas.zoom(), 1.0);
    move({400, 300}); QVERIFY(qAbs(cursor.last()[0].toDouble()) < 1e-9);
    QVERIFY(qAbs(cursor.last()[1].toDouble()) < 1e-9);
    // Escape cancels a pending zoom-out box, including its later mouse release.
    QTest::mousePress(&canvas, Qt::LeftButton, Qt::NoModifier, QPoint(300, 200));
    move({500, 400}, Qt::LeftButton);
    QTest::keyClick(&canvas, Qt::Key_Escape);
    QTest::mouseRelease(&canvas, Qt::LeftButton, Qt::NoModifier, QPoint(500, 400));
    QCOMPARE(canvas.zoom(), 1.0);
    // Middle-button panning remains available in zoom mode.
    QTest::mousePress(&canvas, Qt::MiddleButton, Qt::NoModifier, QPoint(400, 300));
    move({450, 300}, Qt::MiddleButton);
    QTest::mouseRelease(&canvas, Qt::MiddleButton, Qt::NoModifier, QPoint(450, 300));
    move({400, 300}); QVERIFY(cursor.last()[0].toDouble() < 0);
}


void TstMapCanvas::parallelGeometryAndFusedStatistics()
{
    auto data = sample();
    for (int i = 0; i < 12000; ++i) data.addWay({100 + i, {1, 2, 3, 4, 1}, {{"building", "yes"}, {"name", QString::number(i)}}});
    data.addNode({99, 1000, 1000, {{"invalid-coordinate-tag", "still counted"}}});
    const auto serial = app::buildMapScene(data, nullptr, {}, 1);
    double previous = -1;
    const auto parallel = app::buildMapScene(data, nullptr, [&](double p) { QVERIFY(p >= previous); previous = p; }, 4);
    QVERIFY(serial && parallel); QCOMPARE(serial->features.size(), parallel->features.size());
    for (int i = 0; i < serial->features.size(); ++i) {
        QCOMPARE(serial->features[i].id, parallel->features[i].id);
        QCOMPARE(serial->features[i].path, parallel->features[i].path);
    }
    QHash<QString, qint64> expected;
    for (const auto &tag : osm::computeStats(data).tagKeyCounts) expected.insert(tag.key, tag.count);
    QCOMPARE(parallel->tagKeyCounts, expected); QCOMPARE(serial->tagKeyCounts, expected);
    std::atomic_bool cancel{false};
    QVERIFY(!app::buildMapScene(data, &cancel, [&](double p) { if (p > .36) cancel = true; }, 4));
}
void TstMapCanvas::browserFileDropSignalsPath()
{
    DropCanvas canvas;
    canvas.resize(320, 240);
    QSignalSpy browserDropped(&canvas, &app::MapCanvasWidget::browserFileDropped);
    QSignalSpy filesDropped(&canvas, &app::MapCanvasWidget::filesDropped);

    const QString path = QDir(QDir::tempPath()).filePath(
        QStringLiteral("browser drop 道路.osm"));
    const QString expected = QDir::cleanPath(QFileInfo(path).absoluteFilePath());
    std::unique_ptr<QMimeData> mime(app::createBrowserFileMimeData(path));
    QVERIFY(mime);

    QDropEvent browserEvent(QPointF(20, 20), Qt::CopyAction, mime.get(),
                            Qt::LeftButton, Qt::NoModifier);
    canvas.dropEvent(&browserEvent);
    QCOMPARE(browserDropped.count(), 1);
    QCOMPARE(browserDropped.first().at(0).toString(), expected);
    QCOMPARE(filesDropped.count(), 0);

    QMimeData urlMime;
    urlMime.setUrls({QUrl::fromLocalFile(path)});
    QDropEvent urlEvent(QPointF(20, 20), Qt::CopyAction, &urlMime,
                        Qt::LeftButton, Qt::NoModifier);
    canvas.dropEvent(&urlEvent);
    QCOMPARE(browserDropped.count(), 1);
    QCOMPARE(filesDropped.count(), 1);
    const QStringList droppedPaths = filesDropped.first().at(0).toStringList();
    QCOMPARE(droppedPaths.size(), 1);
    QCOMPARE(QDir::cleanPath(droppedPaths.first()), expected);
}

void TstMapCanvas::contextMenuPicksUnderCursor()
{
    // 右键菜单契约：编辑会话内先把鼠标下的要素选中，再发请求；落点坐标要能
    // 反算回经纬度（右键「粘贴到此处」用它）。非编辑状态下只弹菜单、不改选择。
    osm::OsmData data;
    data.addNode({1, 0, -.6, {}});
    data.addNode({2, 0, .6, {}});
    data.addNode({3, 0, 0, {}});
    data.addWay({10, {1, 2}, {{"highway", "primary"}}});
    const auto scene = app::buildMapScene(data);
    app::MapCanvasWidget canvas;
    canvas.resize(800, 600);
    canvas.setMapLayers({{"test.osm", scene, 7}});
    canvas.setBounds({true, -1, -1, 1, 1});
    canvas.setEditingEnabled(true);
    QSignalSpy requested(&canvas, &app::MapCanvasWidget::contextMenuRequested);

    double lon = 0, lat = 0;
    QVERIFY(!canvas.rightClickGeo(&lon, &lat));
    const QPoint center(400, 300);
    QContextMenuEvent event(QContextMenuEvent::Mouse, center, canvas.mapToGlobal(center));
    QApplication::sendEvent(&canvas, &event);
    QCOMPARE(requested.size(), 1);
    QCOMPARE(canvas.selectedElement().layer, 0);
    QCOMPARE(canvas.selectedElement().id(), qint64(3));
    QVERIFY(canvas.rightClickGeo(&lon, &lat));
    QVERIFY(qAbs(lon) < .05);
    QVERIFY(qAbs(lat) < .05);

    // 点空白处：选择清空，菜单照样请求（缩放类动作仍可用）
    QContextMenuEvent blank(QContextMenuEvent::Mouse, QPoint(100, 100),
                            canvas.mapToGlobal(QPoint(100, 100)));
    QApplication::sendEvent(&canvas, &blank);
    QCOMPARE(requested.size(), 2);
    QVERIFY(!canvas.selectedElement().valid());

    // 非编辑状态：不动选择
    canvas.setEditingEnabled(false);
    QContextMenuEvent browse(QContextMenuEvent::Mouse, center, canvas.mapToGlobal(center));
    QApplication::sendEvent(&canvas, &browse);
    QCOMPARE(requested.size(), 3);
    QVERIFY(!canvas.selectedElement().valid());
}

void TstMapCanvas::draftPreviewPersistsUntilApplied()
{
    // 右键画完到点「应用」之间，要素必须已经画在画布上：不然用户以为没画上，
    // 转头又点一次绘制工具。预览由主窗口在 drawingFinished 后推回来，画布只
    // 负责把它摆在那里，应用/取消/停止编辑时再清掉。
    auto data = sample();
    const auto scene = app::buildMapScene(data);
    app::MapCanvasWidget canvas;
    canvas.resize(800, 600);
    canvas.setMapLayers({{"test.osm", scene, 7}});
    canvas.setBounds({true, -1, -1, 1, 1});
    canvas.setEditingEnabled(true);
    canvas.setTool(app::MapCanvasWidget::Tool::Area);
    canvas.show();

    int finishes = 0;
    QVector<QPointF> drawn;
    QObject::connect(&canvas, &app::MapCanvasWidget::drawingFinished, &canvas,
                     [&](int, bool, const QVector<QPointF> &pts) { ++finishes; drawn = pts; });
    QTest::mouseClick(&canvas, Qt::LeftButton, Qt::NoModifier, QPoint(300, 300));
    QTest::mouseClick(&canvas, Qt::LeftButton, Qt::NoModifier, QPoint(430, 300));
    QTest::mouseClick(&canvas, Qt::LeftButton, Qt::NoModifier, QPoint(430, 400));
    QTest::mouseClick(&canvas, Qt::RightButton, Qt::NoModifier, QPoint(430, 400));
    QCOMPARE(finishes, 1);
    QCOMPARE(drawn.size(), 3);

    // 画布本身不接管提交：还没人推坐标时没有预览
    QVERIFY(!canvas.hasDraftGeometry());
    const QImage bare = canvas.grab().toImage();
    canvas.setDraftGeometry(1, true, drawn);
    QVERIFY(canvas.hasDraftGeometry());
    QVERIFY2(canvas.grab().toImage() != bare, "未应用的草稿必须在画布上真的画出来");

    // 应用之后由主窗口清掉
    canvas.clearDraftGeometry();
    QVERIFY(!canvas.hasDraftGeometry());

    // 停止编辑时也要清：留着会看起来像已经保存了
    canvas.setDraftGeometry(1, true, drawn);
    canvas.setEditingEnabled(false);
    QVERIFY(!canvas.hasDraftGeometry());
}

void TstMapCanvas::blankClickReportsEmptySelection()
{
    // 点空白要显式通知：pickElement() 的 clearSelection() 在「本来就没选中」时
    // 不发 selectionChanged，光靠那个信号收不到这次点击。
    osm::OsmData data;
    data.addNode({1, 0, 0, {{"name", "中心点"}}});
    data.finalizeBounds();
    const auto scene = app::buildMapScene(data);
    app::MapCanvasWidget canvas;
    canvas.resize(800, 600);
    canvas.setMapLayers({{"test.osm", scene, 7}});
    canvas.setBounds({true, -1, -1, 1, 1});
    QSignalSpy blank(&canvas, &app::MapCanvasWidget::blankClicked);
    QSignalSpy selection(&canvas, &app::MapCanvasWidget::selectionChanged);

    QTest::mouseClick(&canvas, Qt::LeftButton, Qt::NoModifier, QPoint(400, 300));
    QCOMPARE(canvas.selectedElement().id(), qint64(1));
    QCOMPARE(blank.count(), 0); // 点中要素不算点空白
    QVERIFY(selection.count() >= 1);

    QTest::mouseClick(&canvas, Qt::LeftButton, Qt::NoModifier, QPoint(100, 100));
    QVERIFY(!canvas.selectedElement().valid());
    QCOMPARE(blank.count(), 1);
}

void TstMapCanvas::focusOnBoundsCentersFeatureAndScales()
{
    // 查找跳转靠这一条：把一整条要素缩放到视野里，并且中心对齐。
    app::MapCanvasWidget canvas;
    canvas.resize(800, 600);
    canvas.setBounds({true, -1, -1, 1, 1});
    canvas.show();
    const double fitZoom = canvas.zoom();

    // 整幅范围 → 倍数接近 1（留给四周留白，比 1 略小）
    canvas.focusOnBounds({true, -1, -1, 1, 1}, QStringLiteral("全部"));
    QVERIFY2(canvas.zoom() < fitZoom, "缩放到整幅范围应当把倍数降到 1 以下");
    QVERIFY(canvas.zoom() > 0.5);

    // 一条窄路，中心不在画布中心：缩放后它的中心要落在画布中心
    const osm::Bounds target{true, 0.30, 0.40, 0.36, 0.52};
    canvas.focusOnBounds(target, QStringLiteral("测试路"));
    QVERIFY2(canvas.zoom() > 1.0, "窄要素应当放大");

    // QTest::mouseMove 依赖窗口系统投递，离屏/无激活窗口时收不到；这里直接送事件
    // （zoomToolsAndSelectDoesNotPan 里也是这么做的）。
    const auto moveTo = [&canvas](const QPointF &pos) {
        QMouseEvent event(QEvent::MouseMove, pos, pos, Qt::NoButton, Qt::NoButton, Qt::NoModifier);
        QApplication::sendEvent(&canvas, &event);
    };
    moveTo(QPointF(canvas.width() / 2, canvas.height() / 2));
    double lon = 0.0;
    double lat = 0.0;
    QVERIFY(canvas.cursorGeo(&lon, &lat));
    QVERIFY2(std::abs(lon - 0.46) < 1e-3, qPrintable(QStringLiteral("中心经度 %1").arg(lon)));
    QVERIFY2(std::abs(lat - 0.33) < 1e-3, qPrintable(QStringLiteral("中心纬度 %1").arg(lat)));

    // 退化成一个点（节点）：不能算出无穷倍数，沿用点定位的下限
    canvas.focusOnBounds({true, 0.10, 0.20, 0.10, 0.20}, QStringLiteral("节点"));
    QVERIFY(std::isfinite(canvas.zoom()));
    QVERIFY(canvas.zoom() >= 16.0);
    moveTo(QPointF(canvas.width() / 2, canvas.height() / 2));
    QVERIFY(canvas.cursorGeo(&lon, &lat));
    QVERIFY2(std::abs(lon - 0.20) < 1e-3, qPrintable(QStringLiteral("点定位经度 %1").arg(lon)));
    QVERIFY2(std::abs(lat - 0.10) < 1e-3, qPrintable(QStringLiteral("点定位纬度 %1").arg(lat)));
}


QTEST_MAIN(TstMapCanvas)
#include "tst_mapcanvas.moc"
