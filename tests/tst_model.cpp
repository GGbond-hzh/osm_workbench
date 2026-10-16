// ============================================================================
// tst_model.cpp —— 数据模型单元测试（Qt Test）
// 所属：tests（经 ctest 运行，链接 osm_core）
//
// 作用：覆盖 OsmData 的默认状态、元素插入与按 id 查找、clear() 复位、
//       Bounds 默认无效，以及范围推导（nodeExtent → bounds 的三条分支）。
// 思路：不依赖文件 IO，直接构造内存数据断言；用 QCOMPARE 校验字段。
// 调用：由 tests/CMakeLists.txt 注册为 ctest 用例；`ctest` 或直接运行
//       tst_model.exe 执行。
// ============================================================================

#include "data/osm/element.h"
#include "data/osm/osmdata.h"

#include <QtTest>

class TstModel : public QObject
{
    Q_OBJECT
private slots:
    void defaultEmpty();
    void insertAndLookup();
    void clearWorks();
    void boundsDefaultInvalid();
    void boundsDerivedFromNodes();
    void boundsDeclaredWins();
    void boundsDerivedInSummaryOnly();
    void boundsClearedWithData();
};

void TstModel::defaultEmpty()
{
    osm::OsmData data;
    QVERIFY(data.isEmpty());
    QCOMPARE(data.nodes.size(), 0);
    QCOMPARE(data.ways.size(), 0);
    QCOMPARE(data.relations.size(), 0);
}

void TstModel::insertAndLookup()
{
    osm::OsmData data;
    osm::Node node;
    node.id = 42;
    node.lat = 39.905;
    node.lon = 116.397;
    node.tags = {{QStringLiteral("name"), QStringLiteral("测试点")}};
    data.nodes.insert(node.id, node);
    QVERIFY(!data.isEmpty());
    QVERIFY(data.nodes.contains(42));
    QCOMPARE(data.nodes.value(42).tags.first().key, QStringLiteral("name"));

    osm::Way way;
    way.id = 7;
    way.nodeIds = {42, 43};
    data.ways.insert(way.id, way);
    QCOMPARE(data.ways.value(7).nodeIds, (QVector<qint64>{42, 43}));

    osm::Relation relation;
    relation.id = 5;
    relation.members = {{osm::RelationMember::Type::Way, 7, QStringLiteral("outer")}};
    data.relations.insert(relation.id, relation);
    QCOMPARE(data.relations.value(5).members.first().role, QStringLiteral("outer"));
    QCOMPARE(data.relations.value(5).members.first().ref, qint64(7));
}

void TstModel::clearWorks()
{
    osm::OsmData data;
    osm::Node node;
    node.id = 1;
    data.nodes.insert(1, node);
    data.sourceFile = QStringLiteral("a.osm");
    data.clear();
    QVERIFY(data.isEmpty());
    QVERIFY(data.sourceFile.isEmpty());
}

void TstModel::boundsDefaultInvalid()
{
    osm::OsmData data;
    QVERIFY(!data.bounds.valid);
    // 一个节点都没有时，推导范围也不该凭空有效
    data.finalizeBounds();
    QVERIFY(!data.bounds.valid);
}

// 文件没声明 <bounds> 时（PBF、部分 XML），用节点经纬度极值兜底。
// 这正是「解析完 PBF 没有地图范围」那个问题的回归测试。
void TstModel::boundsDerivedFromNodes()
{
    osm::OsmData data;
    auto addNode = [&data](qint64 id, double lat, double lon) {
        osm::Node n;
        n.id = id;
        n.lat = lat;
        n.lon = lon;
        data.addNode(n);
    };
    addNode(1, 39.90, 116.40);
    addNode(2, 39.95, 116.35);
    addNode(3, 39.88, 116.44);   // 最小纬度、最大经度
    addNode(4, 39.93, 116.38);

    // finalizeBounds() 之前不应有声明范围——推导值不算「文件声明的范围」
    QVERIFY(!data.bounds.valid);

    data.finalizeBounds();
    QVERIFY(data.bounds.valid);
    QCOMPARE(data.bounds.minLat, 39.88);
    QCOMPARE(data.bounds.maxLat, 39.95);
    QCOMPARE(data.bounds.minLon, 116.35);
    QCOMPARE(data.bounds.maxLon, 116.44);
}

// 文件自己声明了范围就以声明为准，不能被推导值覆盖（XML 的 <bounds> 常带
// 边距，比要素实际占据的范围大；覆盖掉会让画布视野莫名收缩）。
void TstModel::boundsDeclaredWins()
{
    osm::OsmData data;
    data.bounds = osm::Bounds{true, 30.0, 100.0, 50.0, 130.0};

    osm::Node n;
    n.id = 1;
    n.lat = 39.90;
    n.lon = 116.40;
    data.addNode(n);

    data.finalizeBounds();
    QCOMPARE(data.bounds.minLat, 30.0);
    QCOMPARE(data.bounds.maxLat, 50.0);
    QCOMPARE(data.bounds.minLon, 100.0);
    QCOMPARE(data.bounds.maxLon, 130.0);
}

// summaryOnly 下节点不入库（GUI 导入省级数据的路径），范围只能靠 addNode 顺带
// 累计——这条路径一旦退化，GUI 就再也拿不到范围。
void TstModel::boundsDerivedInSummaryOnly()
{
    osm::OsmData data;
    data.summaryOnly = true;

    osm::Node a;
    a.id = 1;
    a.lat = 30.5;
    a.lon = 114.2;
    osm::Node b;
    b.id = 2;
    b.lat = 31.5;
    b.lon = 115.8;
    data.addNode(a);
    data.addNode(b);

    QCOMPARE(data.nodes.size(), 0);      // 确实没入库
    QCOMPARE(data.summaryNodeCount, qint64(2));

    data.finalizeBounds();
    QVERIFY(data.bounds.valid);
    QCOMPARE(data.bounds.minLat, 30.5);
    QCOMPARE(data.bounds.maxLat, 31.5);
    QCOMPARE(data.bounds.minLon, 114.2);
    QCOMPARE(data.bounds.maxLon, 115.8);
}

// clear() 必须把推导范围一并复位，否则「新建工作区」后画布还留着上一个文件的视野
void TstModel::boundsClearedWithData()
{
    osm::OsmData data;
    osm::Node n;
    n.id = 1;
    n.lat = 39.90;
    n.lon = 116.40;
    data.addNode(n);
    data.finalizeBounds();
    QVERIFY(data.bounds.valid);

    data.clear();
    QVERIFY(!data.bounds.valid);
    QVERIFY(!data.nodeExtent.valid);
    data.finalizeBounds();
    QVERIFY(!data.bounds.valid);
}

QTEST_APPLESS_MAIN(TstModel)
#include "tst_model.moc"
