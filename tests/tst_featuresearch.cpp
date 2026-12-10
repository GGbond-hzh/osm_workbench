// ============================================================================
// tst_featuresearch.cpp —— 检索层的单元测试
//
// 作用：守住「查询串怎么解释」「命中哪些、顺序如何、范围边界」这几条。
//       直接构造一个 MapScene，不牵扯解析与渲染。
// ============================================================================

#include "featuresearch.h"

#include <QRectF>
#include <QSet>
#include <QString>
#include <QtTest>

#include <cmath>
#include <memory>

using namespace app;

namespace {

osm::Tag tag(const char *key, const char *value)
{
    return {QString::fromUtf8(key), QString::fromUtf8(value)};
}

MapFeature feature(qint64 id, int layer, const QVector<osm::Tag> &tags, const QRectF &bounds)
{
    MapFeature f;
    f.id = id;
    f.layer = layer;
    f.tags = tags;
    f.bounds = bounds;
    f.area = layer == 2;
    return f;
}

// 场景结构刻意模仿 buildMapScene()：关系先入 features，路径随后追加。
std::shared_ptr<MapScene> makeScene()
{
    auto scene = std::make_shared<MapScene>();
    scene->bounds = {true, 30.0, 120.0, 30.2, 120.2};

    scene->pointIds = {101, 102, 103};
    scene->points = {QPointF(120.00, 30.00), QPointF(120.10, 30.10), QPointF(120.20, 30.20)};
    scene->pointTags.insert(0, {tag("name", "人民广场")});
    // 102 故意不带标签：名称/键值模式不该扫到它，ID 模式必须扫到
    scene->pointTags.insert(2, {tag("name", "饮水点"), tag("amenity", "drinking_water")});

    scene->features.append(feature(301, 2, {tag("name", "人民公园"), tag("leisure", "park")},
                                   QRectF(120.0, 30.0, 0.2, 0.2)));
    scene->features.append(feature(202, 1, {tag("name", "人民路辅路"), tag("highway", "residential")},
                                   QRectF(120.01, 30.01, 0.05, 0.05)));
    scene->features.append(feature(201, 1, {tag("name", "人民路"), tag("highway", "primary")},
                                   QRectF(120.0, 30.0, 0.1, 0.1)));
    scene->features.append(feature(203, 1, {tag("name", "Main Street"), tag("highway", "primary")},
                                   QRectF(120.1, 30.1, 0.02, 0.02)));
    return scene;
}

} // namespace

class TestFeatureSearch : public QObject {
    Q_OBJECT
private slots:
    void init();
    void modeIsDecidedByShape();
    void nameMatchIsContainsAndCaseInsensitive();
    void idIsExactAndIncludesUntaggedNodes();
    void tagExpressionMatchesKeyAndValue();
    void tagExpressionWithoutValueMatchesAnyKey();
    void hitsCarrySelectionAndBounds();
    void waysComeBeforeRelations();
    void limitTruncatesResults();
    void emptyQueryAndUnknownQueryReturnNothing();
    void displayNameFallsBackToTypeAndId();

private:
    std::shared_ptr<MapScene> m_scene;
};

void TestFeatureSearch::init()
{
    m_scene = makeScene();
}

void TestFeatureSearch::modeIsDecidedByShape()
{
    QCOMPARE(searchModeFor(QStringLiteral("人民路")), SearchMode::Name);
    QCOMPARE(searchModeFor(QStringLiteral("201")), SearchMode::Id);
    QCOMPARE(searchModeFor(QStringLiteral("#201")), SearchMode::Id);
    QCOMPARE(searchModeFor(QStringLiteral(" 201 ")), SearchMode::Id);
    // 编辑中新建的要素是负数 ID，用户看到的也是「-5」，得能直接查
    QCOMPARE(searchModeFor(QStringLiteral("-5")), SearchMode::Id);
    QCOMPARE(searchModeFor(QStringLiteral("#-5")), SearchMode::Id);
    QCOMPARE(searchModeFor(QStringLiteral("-")), SearchMode::Name);
    QCOMPARE(searchModeFor(QStringLiteral("amenity=drinking_water")), SearchMode::TagExpression);
    QCOMPARE(searchModeFor(QStringLiteral("amenity=")), SearchMode::TagExpression);
    // '=' 打头是手滑，不该被当成键值查询（键为空会查不出任何东西，更难解释）
    QCOMPARE(searchModeFor(QStringLiteral("=x")), SearchMode::Name);
}

void TestFeatureSearch::nameMatchIsContainsAndCaseInsensitive()
{
    const auto hits = searchFeatures(QStringLiteral("test.osm"), m_scene, QStringLiteral("人民路"));
    QCOMPARE(hits.size(), 2); // 人民路 + 人民路辅路；人民公园不含「人民路」

    QSet<qint64> ids;
    for (const auto &hit : hits)
        ids.insert(hit.id);
    QVERIFY(ids.contains(201));
    QVERIFY(ids.contains(202));

    const auto ascii = searchFeatures(QStringLiteral("test.osm"), m_scene, QStringLiteral("main street"));
    QCOMPARE(ascii.size(), 1);
    QCOMPARE(ascii.first().id, qint64(203));
}

void TestFeatureSearch::idIsExactAndIncludesUntaggedNodes()
{
    const auto way = searchFeatures(QStringLiteral("test.osm"), m_scene, QStringLiteral("201"));
    QCOMPARE(way.size(), 1);
    QCOMPARE(way.first().layer, 1);

    // 102 没有标签，名称模式永远找不到它，但按 ID 必须能找到
    const auto node = searchFeatures(QStringLiteral("test.osm"), m_scene, QStringLiteral("102"));
    QCOMPARE(node.size(), 1);
    QCOMPARE(node.first().layer, 0);
    QCOMPARE(node.first().index, 1);

    // ID 是精确匹配：「20」不能命中 201/202/203
    QVERIFY(searchFeatures(QStringLiteral("test.osm"), m_scene, QStringLiteral("20")).isEmpty());

    // 编辑中新建的要素是负数 ID：按「-5」要能查回来（用的是同一个精确比较分支）
    m_scene->features.append(feature(-5, 1, {tag("highway", "residential")},
                                     QRectF(120.2, 30.2, 0.01, 0.01)));
    const auto fresh = searchFeatures(QStringLiteral("test.osm"), m_scene, QStringLiteral("-5"));
    QCOMPARE(fresh.size(), 1);
    QCOMPARE(fresh.first().id, qint64(-5));
}

void TestFeatureSearch::tagExpressionMatchesKeyAndValue()
{
    const auto hits =
        searchFeatures(QStringLiteral("test.osm"), m_scene, QStringLiteral("amenity=drinking_water"));
    QCOMPARE(hits.size(), 1);
    QCOMPARE(hits.first().id, qint64(103));

    // 值不区分大小写；键同理
    QCOMPARE(searchFeatures(QStringLiteral("test.osm"), m_scene,
                            QStringLiteral("AMENITY=Drinking_Water")).size(), 1);
    // 值必须全等：drinking 只是前缀，不该命中
    QVERIFY(searchFeatures(QStringLiteral("test.osm"), m_scene, QStringLiteral("amenity=drinking"))
                .isEmpty());
    // 同一键可命中多条
    QCOMPARE(searchFeatures(QStringLiteral("test.osm"), m_scene, QStringLiteral("highway=primary"))
                 .size(),
             2);
}

void TestFeatureSearch::tagExpressionWithoutValueMatchesAnyKey()
{
    const auto hits = searchFeatures(QStringLiteral("test.osm"), m_scene, QStringLiteral("amenity="));
    QCOMPARE(hits.size(), 1);
    QCOMPARE(hits.first().id, qint64(103));
}

void TestFeatureSearch::hitsCarrySelectionAndBounds()
{
    const auto hits = searchFeatures(QStringLiteral("test.osm"), m_scene, QStringLiteral("人民公园"));
    QCOMPARE(hits.size(), 1);
    const FeatureHit &hit = hits.first();
    QCOMPARE(hit.layer, 2);
    QVERIFY(hit.valid());
    QCOMPARE(hit.displayName, QStringLiteral("人民公园"));
    QVERIFY(hit.bounds.isValid());

    const MapSelection selection = hit.selection();
    QVERIFY(selection.valid());
    QCOMPARE(selection.id(), qint64(301));
    QCOMPARE(selection.layer, 2);

    // 节点命中：矩形退化成一点，selection 仍然有效（缩放层会走点定位）
    const auto node = searchFeatures(QStringLiteral("test.osm"), m_scene, QStringLiteral("饮水点"));
    QCOMPARE(node.size(), 1);
    QCOMPARE(node.first().bounds.width(), 0.0);
    QCOMPARE(node.first().bounds.height(), 0.0);
    QVERIFY(node.first().selection().valid());
}

void TestFeatureSearch::waysComeBeforeRelations()
{
    // 场景里关系排在路径之前；结果却必须先给路径，否则翻页第一下就跳到公园，
    // 而用户搜「人民」时想看的多半是路。
    const auto hits = searchFeatures(QStringLiteral("test.osm"), m_scene, QStringLiteral("人民"));
    QCOMPARE(hits.size(), 4); // 人民广场(节点) + 人民路、人民路辅路(路径) + 人民公园(关系)
    QCOMPARE(hits.at(0).layer, 0); // 节点优先
    QCOMPARE(hits.at(1).layer, 1);
    QCOMPARE(hits.at(2).layer, 1);
    QCOMPARE(hits.at(3).layer, 2);
}

void TestFeatureSearch::limitTruncatesResults()
{
    const auto capped = searchFeatures(QStringLiteral("test.osm"), m_scene, QStringLiteral("人民"), 2);
    QCOMPARE(capped.size(), 2);

    // limit <= 0 视为不查，不是「不限量」——上限是这里唯一的保护
    QVERIFY(searchFeatures(QStringLiteral("test.osm"), m_scene, QStringLiteral("人民"), 0).isEmpty());
}

void TestFeatureSearch::emptyQueryAndUnknownQueryReturnNothing()
{
    QVERIFY(searchFeatures(QStringLiteral("test.osm"), m_scene, QString()).isEmpty());
    QVERIFY(searchFeatures(QStringLiteral("test.osm"), m_scene, QStringLiteral("   ")).isEmpty());
    QVERIFY(searchFeatures(QStringLiteral("test.osm"), m_scene, QStringLiteral("查无此地")).isEmpty());
    // 空场景不能崩
    QVERIFY(searchFeatures(QStringLiteral("test.osm"), nullptr, QStringLiteral("人民")).isEmpty());
}

void TestFeatureSearch::displayNameFallsBackToTypeAndId()
{
    QCOMPARE(featureDisplayName({tag("name", "人民路")}, 1, 201), QStringLiteral("人民路"));
    // name 缺失时退到 name:zh / ref
    QCOMPARE(featureDisplayName({tag("name:zh", "西湖")}, 1, 1), QStringLiteral("西湖"));
    QCOMPARE(featureDisplayName({tag("ref", "G4")}, 1, 1), QStringLiteral("G4"));
    // 一个名字都没有：至少能看出类型和编号
    const QString fallback = featureDisplayName({tag("highway", "primary")}, 1, 201);
    QVERIFY(fallback.contains(QStringLiteral("201")));
}

QTEST_MAIN(TestFeatureSearch)

#include "tst_featuresearch.moc"
