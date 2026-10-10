// ============================================================================
// tst_model.cpp —— 数据模型单元测试（Qt Test）
// 所属：tests（经 ctest 运行，链接 osm_core）
//
// 作用：覆盖 OsmData 的默认状态、元素插入与按 id 查找、clear() 复位、
//       Bounds 默认无效。
// 思路：不依赖文件 IO，直接构造内存数据断言；用 QCOMPARE 校验字段。
// 调用：由 tests/CMakeLists.txt 注册为 ctest 用例；`ctest` 或直接运行
//       tst_model.exe 执行。
// ============================================================================

#include "model/element.h"
#include "model/osmdata.h"

#include <QtTest>

class TstModel : public QObject
{
    Q_OBJECT
private slots:
    void defaultEmpty();
    void insertAndLookup();
    void clearWorks();
    void boundsDefaultInvalid();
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
}

QTEST_APPLESS_MAIN(TstModel)
#include "tst_model.moc"
