// ============================================================================
// tst_labelengine.cpp —— 标注引擎单元测试
// 所属：tests
//
// 作用：验证名称回退链、类别判定、面要素内部点、屏幕空间贪心放置与沿线排字。
// 思路：分两组。第一组走真实链路（OsmData → buildMapScene → labels），
//       验证抽取规则；第二组手工构造 MapScene，直接驱动 LabelPlacer，验证
//       碰撞与几何——这组不依赖解析器，像素断言也只取角度这类与字体无关的量。
//       必须用 offscreen 平台：字体度量需要 QGuiApplication，但测试不弹窗。
//       刻意使用 ASCII 名称：验证的是回退链的顺序逻辑，不是编码转换；带中文
//       字面量会把测试绑死在源文件编码上（MSVC 对无 BOM 的 UTF-8 会按当前
//       ANSI 代码页解析），在 CI 上很脆。
// ============================================================================

#include "data/osm/osmdata.h"
#include "labelmodel.h"
#include "labelplacer.h"
#include "mapscene.h"

#include <QGuiApplication>
#include <QTransform>
#include <QtTest>
#include <cmath>

using namespace app;

namespace {

osm::Tag tag(const char *key, const char *value)
{
    return osm::Tag{QString::fromLatin1(key), QString::fromLatin1(value)};
}

void addNode(osm::OsmData &data, qint64 id, double lon, double lat,
             QVector<osm::Tag> tags = {})
{
    osm::Node node;
    node.id = id;
    node.lon = lon;
    node.lat = lat;
    node.tags = std::move(tags);
    data.nodes.insert(id, node);
}

void addWay(osm::OsmData &data, qint64 id, const QVector<qint64> &nodeIds,
            QVector<osm::Tag> tags)
{
    osm::Way way;
    way.id = id;
    way.nodeIds = nodeIds;
    way.tags = std::move(tags);
    data.ways.insert(id, way);
}

// 一栋带名称的建筑、一条只带 ref 的主干道、一栋只有门牌的楼、一个地名节点。
osm::OsmData sampleData()
{
    osm::OsmData data;
    addNode(data, 1, 0.000, 0.000);
    addNode(data, 2, 0.010, 0.000);
    addNode(data, 3, 0.010, 0.010);
    addNode(data, 4, 0.000, 0.010);
    // name:zh 与 name 刻意不同，用来验证回退顺序。
    addNode(data, 5, 0.005, 0.005, {tag("place", "city"), tag("name", "Lhasa-Default"),
                                    tag("name:zh", "Lhasa-ZH")});
    addWay(data, 100, {1, 2, 3, 4, 1}, {tag("building", "yes"),
                                        tag("name", "Test Building"), tag("ref", "B-1")});
    addWay(data, 101, {1, 3}, {tag("highway", "primary"), tag("ref", "G318")});
    addWay(data, 102, {1, 2, 3, 4, 1}, {tag("building", "yes"), tag("ref", "12")});
    return data;
}

QStringList labelTexts(const MapScene &scene)
{
    QStringList texts;
    texts.reserve(scene.labels.size());
    for (const auto &label : scene.labels)
        texts << label.text;
    return texts;
}

const LabelCandidate *findLabel(const MapScene &scene, const QString &text)
{
    for (const auto &label : scene.labels)
        if (label.text == text)
            return &label;
    return nullptr;
}

// 手工场景：只有标注候选，没有几何；放置逻辑不依赖 features。
void addCandidate(MapScene &scene, qint64 id, const QString &text, int rank,
                  QPointF anchor, LabelClass cls = LabelClass::Poi)
{
    LabelCandidate candidate;
    candidate.featureId = id;
    candidate.layer = 0;
    candidate.kind = LabelCandidate::Point;
    candidate.cls = cls;
    candidate.rank = qint16(rank);
    candidate.minZoom = 0;
    candidate.anchor = anchor;
    candidate.bounds = QRectF(anchor, QSizeF(0, 0));
    candidate.text = text;
    scene.labels.append(candidate);
}

} // namespace

class TestLabelEngine : public QObject {
    Q_OBJECT
private slots:
    void nameFallbackChain();
    void refOnlyForRoads();
    void areaAnchorStaysInside();
    void concaveAreaUsesInteriorPoint();
    void greedyKeepsHigherRank();
    void nearbyPointsUseAlternateDirection();
    void zoomGateHidesMinorLabels();
    void lineLabelFollowsPath();
    void longClippedRoadAndSubpathGaps();
    void cancelledPlacement();
    void overlongTextIsDropped();
    void fontShrinksWithZoom();
    void fontShrinksWhenCrowded();
};

void TestLabelEngine::nameFallbackChain()
{
    const auto scene = buildMapScene(sampleData(), nullptr, {}, 1);
    QVERIFY(scene);
    const auto texts = labelTexts(*scene);
    // name:zh 优先于 name：中文数据里两者常常不一致。
    QVERIFY(texts.contains(QStringLiteral("Lhasa-ZH")));
    QVERIFY(!texts.contains(QStringLiteral("Lhasa-Default")));
    QVERIFY(texts.contains(QStringLiteral("Test Building")));
}

void TestLabelEngine::refOnlyForRoads()
{
    const auto scene = buildMapScene(sampleData(), nullptr, {}, 1);
    QVERIFY(scene);
    const auto texts = labelTexts(*scene);
    // 无名称的主干道退回编号。
    QVERIFY(texts.contains(QStringLiteral("G318")));
    // 建筑的门牌号不是地名，不能顶上来。
    QVERIFY(!texts.contains(QStringLiteral("12")));
}

void TestLabelEngine::areaAnchorStaysInside()
{
    const auto scene = buildMapScene(sampleData(), nullptr, {}, 1);
    QVERIFY(scene);
    int areas = 0;
    for (const auto &label : scene->labels) {
        if (label.kind != LabelCandidate::Area)
            continue;
        ++areas;
        QVERIFY(label.source >= 0);
        QVERIFY(label.source < scene->features.size());
        QVERIFY(scene->features[label.source].path.contains(label.anchor));
    }
    QVERIFY(areas > 0);
}

void TestLabelEngine::concaveAreaUsesInteriorPoint()
{
    // U 形地块：包围盒中心落在凹口里（多边形外），必须靠 polylabel 找回内部点。
    osm::OsmData data;
    const double outline[8][2] = {{0, 0}, {10, 0}, {10, 10}, {7, 10},
                                  {7, 3}, {3, 3}, {3, 10}, {0, 10}};
    QVector<qint64> ids;
    for (int i = 0; i < 8; ++i) {
        const qint64 id = 200 + i;
        addNode(data, id, outline[i][0] * 0.001, outline[i][1] * 0.001);
        ids.append(id);
    }
    ids.append(ids.first());
    addWay(data, 300, ids, {tag("landuse", "residential"), tag("name", "U Shape")});

    const auto scene = buildMapScene(data, nullptr, {}, 1);
    QVERIFY(scene);
    const auto *label = findLabel(*scene, QStringLiteral("U Shape"));
    QVERIFY(label);
    QCOMPARE(label->kind, LabelCandidate::Area);
    const auto &feature = scene->features[label->source];
    QVERIFY2(feature.path.contains(label->anchor), "interior point fell outside the polygon");
    // 内部点应当明显偏离包围盒中心，否则说明 polylabel 根本没跑（快速路径命中）。
    QVERIFY(QLineF(label->anchor, feature.bounds.center()).length() > 0.0005);
}

void TestLabelEngine::greedyKeepsHigherRank()
{
    MapScene scene;
    scene.bounds = osm::Bounds{true, 0.0, 0.0, 10.0, 10.0};
    addCandidate(scene, 1, QStringLiteral("High"), 900, QPointF(5, 5));
    addCandidate(scene, 2, QStringLiteral("Low"), 300, QPointF(5, 5));

    QTransform transform;
    transform.scale(60, 60);
    LabelPlacementOptions options;
    // 只给一个名额，验证的是「排序让高分先拿到位置」，而不是碰撞本身——
    // 同锚点的两个短标注本来就会各占一侧（那是 8 向候选的正常行为）。
    options.maxLabels = 1;
    LabelPlacer placer(QSize(800, 600), 1.0, transform, options, false);
    placer.addScene(scene, 7);
    const auto placed = placer.solve();
    QCOMPARE(placed.size(), 1);
    QCOMPARE(placed.first().featureId, qint64(1));
}

void TestLabelEngine::nearbyPointsUseAlternateDirection()
{
    MapScene scene;
    scene.bounds = osm::Bounds{true, 0.0, 0.0, 10.0, 10.0};
    addCandidate(scene, 1, QStringLiteral("AA"), 500, QPointF(5, 5));
    addCandidate(scene, 2, QStringLiteral("BB"), 500, QPointF(5.002, 5));

    QTransform transform;
    transform.scale(60, 60);
    LabelPlacementOptions options;
    options.maxLabels = 10;
    LabelPlacer placer(QSize(800, 600), 1.0, transform, options, false);
    placer.addScene(scene, 7);
    const auto placed = placer.solve();
    // 第一个占掉右侧，第二个应当换到左/上/下而不是被直接丢弃。
    QCOMPARE(placed.size(), 2);
    QVERIFY(placed[0].rect != placed[1].rect);
}

void TestLabelEngine::zoomGateHidesMinorLabels()
{
    MapScene scene;
    scene.bounds = osm::Bounds{true, 0.0, 0.0, 10.0, 10.0};
    addCandidate(scene, 1, QStringLiteral("Shop"), 300, QPointF(5, 5), LabelClass::Poi);
    scene.labels.first().minZoom = 16;

    QTransform transform;
    transform.scale(60, 60);
    LabelPlacementOptions options;
    LabelPlacer placer(QSize(800, 600), 1.0, transform, options, false);
    placer.addScene(scene, 7);
    QCOMPARE(placer.candidateCount(), qsizetype(0));
    QVERIFY(placer.solve().isEmpty());
}

void TestLabelEngine::lineLabelFollowsPath()
{
    MapScene scene;
    scene.bounds = osm::Bounds{true, 0.0, 0.0, 10.0, 10.0};
    MapFeature road;
    road.id = 42;
    road.layer = 1;
    road.style = MapFeature::MajorRoad;
    road.area = false;
    road.path.moveTo(1, 5);
    road.path.lineTo(9, 5);
    road.bounds = road.path.boundingRect();
    scene.features.append(road);

    LabelCandidate candidate;
    candidate.featureId = 42;
    candidate.layer = 1;
    candidate.kind = LabelCandidate::Line;
    candidate.cls = LabelClass::MajorRoad;
    candidate.rank = 700;
    candidate.minZoom = 0;
    candidate.source = 0;
    candidate.anchor = QPointF(5, 5);
    candidate.bounds = road.bounds;
    candidate.text = QStringLiteral("Jiangsu Rd");
    scene.labels.append(candidate);

    QTransform transform;
    transform.scale(60, 60);
    LabelPlacementOptions options;
    LabelPlacer placer(QSize(800, 600), 1.0, transform, options, false);
    placer.addScene(scene, 7);
    QCOMPARE(placer.candidateCount(), qsizetype(1));
    const auto placed = placer.solve();
    QCOMPARE(placed.size(), 1);
    // 水平道路上的每个字都该接近 0°（正负一个很小的容差，字体无关）。
    QCOMPARE(placed.first().glyphs.size(), 10);
    for (qreal angle : placed.first().glyphAngles)
        QVERIFY(std::abs(angle) < 0.05);
    // 文字应压在 y=300 这条线上（基线偏移很小）。
    for (const auto &glyph : placed.first().glyphs)
        QVERIFY(std::abs(glyph.y() - 300.0) < 12.0);
}

void TestLabelEngine::longClippedRoadAndSubpathGaps()
{
    MapScene scene;
    scene.bounds = {true, -1e7, -1e7, 1e7, 1e7};
    MapFeature road;
    road.id = 1;
    road.path.moveTo(-1e7, 300);
    road.path.lineTo(1e7, 300);
    road.bounds = road.path.boundingRect();
    scene.features.append(road);
    LabelCandidate candidate;
    candidate.featureId = 1;
    candidate.kind = LabelCandidate::Line;
    candidate.layer = 1;
    candidate.cls = LabelClass::MinorRoad;
    candidate.rank = 500;
    candidate.minZoom = 0;
    candidate.source = 0;
    candidate.bounds = road.bounds;
    candidate.text = QStringLiteral("Clipped road");
    scene.labels.append(candidate);
    LabelPlacementOptions options;
    options.dynamicSize = false;
    LabelPlacer placer(QSize(800, 600), 1, QTransform(), options, false);
    placer.addScene(scene, 7);
    const auto labels = placer.solve();
    QCOMPARE(labels.size(), 1);
    for (const auto &glyph : labels.first().glyphs) {
        QVERIFY(glyph.x() >= -24 && glyph.x() <= 824);
        QVERIFY(std::abs(glyph.y() - 300) < 20);
    }
    // Two short runs cannot be joined across a missing-reference gap to fit text.
    scene.features[0].path = QPainterPath();
    scene.features[0].path.moveTo(200, 300);
    scene.features[0].path.lineTo(210, 300);
    scene.features[0].path.moveTo(600, 300);
    scene.features[0].path.lineTo(610, 300);
    LabelPlacer gaps(QSize(800, 600), 1, QTransform(), options, false);
    gaps.addScene(scene, 7);
    QVERIFY(gaps.solve().isEmpty());
}

void TestLabelEngine::cancelledPlacement()
{
    MapScene scene;
    scene.bounds = {true, 0, 0, 100, 100};
    addCandidate(scene, 1, QStringLiteral("Shop"), 300, QPointF(50, 50));
    bool cancel = false;
    LabelPlacer placer(QSize(800, 600), 1, QTransform(), {}, false,
                       [&] { return cancel; });
    placer.addScene(scene, 7);
    QCOMPARE(placer.candidateCount(), 1);
    cancel = true;
    QVERIFY(placer.solve().isEmpty());
}

void TestLabelEngine::overlongTextIsDropped()
{
    MapScene scene;
    scene.bounds = osm::Bounds{true, 0.0, 0.0, 10.0, 10.0};
    MapFeature road;
    road.id = 43;
    road.layer = 1;
    road.style = MapFeature::Road;
    road.area = false;
    road.path.moveTo(1, 5);
    road.path.lineTo(3, 5);   // 屏幕长度 120px，放不下下面这串字
    road.bounds = road.path.boundingRect();
    scene.features.append(road);

    LabelCandidate candidate;
    candidate.featureId = 43;
    candidate.layer = 1;
    candidate.kind = LabelCandidate::Line;
    candidate.cls = LabelClass::MinorRoad;
    candidate.rank = 500;
    candidate.minZoom = 0;
    candidate.source = 0;
    candidate.anchor = QPointF(2, 5);
    candidate.bounds = road.bounds;
    candidate.text = QStringLiteral("This is an extremely long road name that will not fit");
    scene.labels.append(candidate);

    QTransform transform;
    transform.scale(60, 60);
    LabelPlacementOptions options;
    LabelPlacer placer(QSize(800, 600), 1.0, transform, options, false);
    placer.addScene(scene, 7);
    QVERIFY(placer.solve().isEmpty());
}

// 缩放级别决定的字号：同一份数据，缩得越远字越小。用等价 OSM z 的屏幕尺度
// 造变换（z 级的像素尺度 ≈ 2^z × 256/360 像素每度）。
void TestLabelEngine::fontShrinksWithZoom()
{
    const auto pixelSizeAt = [](double lod) {
        MapScene scene;
        scene.bounds = osm::Bounds{true, -1.0, -1.0, 1.0, 1.0};
        addCandidate(scene, 1, QStringLiteral("Shop"), 300, QPointF(0, 0));

        const double scale = std::pow(2.0, lod) * 256.0 / 360.0;
        QTransform transform(scale, 0, 0, -scale, 400, 300);
        LabelPlacementOptions options;
        LabelPlacer placer(QSize(800, 600), 1.0, transform, options, false);
        placer.addScene(scene, 7);
        placer.solve();
        return placer.fontPixelSize(LabelClass::Poi);
    };
    const int far = pixelSizeAt(12.0);
    const int mid = pixelSizeAt(15.0);
    const int near = pixelSizeAt(18.0);
    QVERIFY2(far < mid, qPrintable(QStringLiteral("far=%1 mid=%2").arg(far).arg(mid)));
    QVERIFY2(mid <= near, qPrintable(QStringLiteral("mid=%1 near=%2").arg(mid).arg(near)));
    QVERIFY(far >= 9);   // 再挤也不能小到读不清
}

// 同一缩放级别下，视口里抢位置的标注越多，字号越小。
void TestLabelEngine::fontShrinksWhenCrowded()
{
    const auto pixelSizeWith = [](int count) {
        MapScene scene;
        scene.bounds = osm::Bounds{true, -1.0, -1.0, 1.0, 1.0};
        const int side = int(std::ceil(std::sqrt(double(count))));
        for (int i = 0; i < count; ++i) {
            // 铺在视口范围内（z16 下 800×600 约对应 ±0.0086 × ±0.0064 度）。
            const double lon = -0.0080 + 0.0160 * (i % side) / std::max(1, side - 1);
            const double lat = -0.0060 + 0.0120 * (i / side) / std::max(1, side - 1);
            addCandidate(scene, i + 1, QStringLiteral("Shop"), 300, QPointF(lon, lat));
        }
        const double scale = std::pow(2.0, 16.0) * 256.0 / 360.0;
        QTransform transform(scale, 0, 0, -scale, 400, 300);
        LabelPlacementOptions options;
        options.maxLabels = 800;
        LabelPlacer placer(QSize(800, 600), 1.0, transform, options, false);
        placer.addScene(scene, 7);
        placer.solve();
        return placer.fontPixelSize(LabelClass::Poi);
    };
    const int sparse = pixelSizeWith(2);
    const int crowded = pixelSizeWith(1600);
    QVERIFY2(crowded < sparse,
             qPrintable(QStringLiteral("sparse=%1 crowded=%2").arg(sparse).arg(crowded)));
}

int main(int argc, char **argv)
{
    // 不强制 offscreen：Windows 的 offscreen 插件会退化成基础字体库，找不到
    // 字体目录时所有文字度量归零——碰撞与沿线排字会「全部放得下」而假通过。
    // 测试本身不建窗口，用默认平台即可。
    QGuiApplication application(argc, argv);
    TestLabelEngine test;
    return QTest::qExec(&test, argc, argv);
}

#include "tst_labelengine.moc"
