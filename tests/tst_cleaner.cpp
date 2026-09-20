#include "cleaner/osmcleaner.h"
#include "model/osmdata.h"

#include <QtTest>

using namespace osm;
using namespace osm::cleaner;

namespace {

Node makeNode(qint64 id, double lat, double lon, QVector<Tag> tags = {})
{
    Node node;
    node.id = id;
    node.lat = lat;
    node.lon = lon;
    node.tags = std::move(tags);
    return node;
}

Tag tag(const QString &key, const QString &value)
{
    return Tag{key, value};
}

// 只启用单条规则，用于隔离测试各规则自身行为
Rules only(Rule rule)
{
    return Rules(rule);
}

QVector<Tag> multipolygonTags()
{
    return {tag(QStringLiteral("type"), QStringLiteral("multipolygon"))};
}

} // namespace

class TstCleaner : public QObject
{
    Q_OBJECT
private slots:
    void invalidCoordinatesRemoved();
    void danglingWayRefsRemoved();
    void wayWithTooFewNodesRemoved();
    void danglingMembersRemoved();
    void relationWithOnlyDanglingMembersRemoved();
    void tagCleanupTrimsAndDedups();
    void orphanNodesRemoved();
    void consecutiveDuplicateWayNodesRemoved();
    void zeroLengthWayRemoved();
    void duplicateNodesMergedAndRefsRemapped();
    void duplicateWaysMergedAndRelationRemapped();
    void invalidMultipolygonRemoved();
    void dirtyTagValuesRemoved();
    void cleanDataUnchangedByAllRules();
    void onlySelectedRuleRuns();
};

void TstCleaner::invalidCoordinatesRemoved()
{
    OsmData data;
    data.nodes.insert(1, makeNode(1, 39.9, 116.4));
    data.nodes.insert(2, makeNode(2, 999.0, 116.4));   // lat 越界
    data.nodes.insert(3, makeNode(3, 39.9, -999.0));   // lon 越界

    const CleanReport report = clean(data, only(Rule::InvalidCoordinates));

    QCOMPARE(data.nodes.size(), 1);
    QVERIFY(data.nodes.contains(1));
    QCOMPARE(report.nodesRemoved, qint64(2));
}

void TstCleaner::danglingWayRefsRemoved()
{
    OsmData data;
    data.nodes.insert(1, makeNode(1, 0.0, 0.0));
    data.nodes.insert(2, makeNode(2, 1.0, 1.0));

    Way way;
    way.id = 10;
    way.nodeIds = {1, 404, 2}; // 404 不存在
    data.ways.insert(10, way);

    const CleanReport report = clean(data, only(Rule::DanglingReferences));

    QCOMPARE(data.ways.value(10).nodeIds, (QVector<qint64>{1, 2}));
    QCOMPARE(report.nodeRefsRemoved, qint64(1));
    QCOMPARE(report.waysRemoved, qint64(0));
}

void TstCleaner::wayWithTooFewNodesRemoved()
{
    OsmData data;
    data.nodes.insert(1, makeNode(1, 0.0, 0.0));

    Way way;
    way.id = 10;
    way.nodeIds = {1, 404}; // 剔除悬空引用后只剩 1 个节点，无法构成几何
    data.ways.insert(10, way);

    const CleanReport report = clean(data, only(Rule::DanglingReferences));

    QVERIFY(data.ways.isEmpty());
    QCOMPARE(report.waysRemoved, qint64(1));
}

void TstCleaner::danglingMembersRemoved()
{
    OsmData data;
    data.nodes.insert(1, makeNode(1, 0.0, 0.0));
    data.nodes.insert(2, makeNode(2, 1.0, 1.0));

    Way way;
    way.id = 10;
    way.nodeIds = {1, 2};
    data.ways.insert(10, way);

    Relation relation;
    relation.id = 100;
    relation.members = {{RelationMember::Type::Way, 10, QStringLiteral("outer")},
                        {RelationMember::Type::Way, 999, QStringLiteral("outer")}};
    data.relations.insert(100, relation);

    const CleanReport report = clean(data, only(Rule::DanglingReferences));

    QCOMPARE(data.relations.value(100).members.size(), 1);
    QCOMPARE(data.relations.value(100).members.first().ref, qint64(10));
    QCOMPARE(report.membersRemoved, qint64(1));
    QCOMPARE(report.relationsRemoved, qint64(0));
}

void TstCleaner::relationWithOnlyDanglingMembersRemoved()
{
    OsmData data;
    Relation relation;
    relation.id = 100;
    relation.members = {{RelationMember::Type::Way, 999, QStringLiteral("outer")}};
    data.relations.insert(100, relation);

    const CleanReport report = clean(data, only(Rule::DanglingReferences));

    QVERIFY(!data.relations.contains(100));
    QCOMPARE(report.relationsRemoved, qint64(1));
}

void TstCleaner::tagCleanupTrimsAndDedups()
{
    OsmData data;
    data.nodes.insert(1,
                      makeNode(1, 0.0, 0.0,
                               {tag(QStringLiteral("  name  "), QStringLiteral("  测试点  ")),
                                tag(QStringLiteral("name"), QStringLiteral("重复键")),
                                tag(QStringLiteral("   "), QStringLiteral("空key")),
                                tag(QStringLiteral("highway"), QString())}));

    const CleanReport report = clean(data, only(Rule::TagCleanup));

    const QVector<Tag> &tags = data.nodes.value(1).tags;
    QCOMPARE(tags.size(), 2);
    QCOMPARE(tags[0].key, QStringLiteral("name"));
    QCOMPARE(tags[0].value, QStringLiteral("测试点"));
    QCOMPARE(tags[1].key, QStringLiteral("highway"));
    QCOMPARE(tags[1].value, QString()); // 空 value 保留
    QCOMPARE(report.tagsRemoved, qint64(2));
}

void TstCleaner::orphanNodesRemoved()
{
    OsmData data;
    data.nodes.insert(1, makeNode(1, 0.0, 0.0)); // 被 way 引用 → 保留
    data.nodes.insert(2, makeNode(2, 1.0, 1.0,
                                  {tag(QStringLiteral("amenity"), QStringLiteral("cafe"))})); // 有标签 → 保留
    data.nodes.insert(3, makeNode(3, 2.0, 2.0)); // 无引用无标签 → 删

    Way way;
    way.id = 10;
    way.nodeIds = {1, 1};
    data.ways.insert(10, way);

    const CleanReport report = clean(data, only(Rule::OrphanNodes));

    QCOMPARE(data.nodes.size(), 2);
    QVERIFY(data.nodes.contains(1));
    QVERIFY(data.nodes.contains(2));
    QCOMPARE(report.nodesRemoved, qint64(1));
}

void TstCleaner::consecutiveDuplicateWayNodesRemoved()
{
    OsmData data;
    data.nodes.insert(1, makeNode(1, 0.0, 0.0));
    data.nodes.insert(2, makeNode(2, 0.0, 0.0)); // 与 1 坐标完全相同
    data.nodes.insert(3, makeNode(3, 1.0, 1.0));

    Way way;
    way.id = 10;
    way.nodeIds = {1, 2, 3};
    data.ways.insert(10, way);

    const CleanReport report = clean(data, only(Rule::DuplicateWayNodes));

    QCOMPARE(data.ways.value(10).nodeIds, (QVector<qint64>{1, 3}));
    QCOMPARE(report.nodeRefsRemoved, qint64(1));
}

void TstCleaner::zeroLengthWayRemoved()
{
    OsmData data;
    data.nodes.insert(1, makeNode(1, 5.0, 5.0));
    data.nodes.insert(2, makeNode(2, 5.0, 5.0)); // 与 1 重合
    data.nodes.insert(3, makeNode(3, 6.0, 6.0));

    Way degenerate;
    degenerate.id = 10;
    degenerate.nodeIds = {1, 2};
    data.ways.insert(10, degenerate);

    Way normal;
    normal.id = 11;
    normal.nodeIds = {1, 3};
    data.ways.insert(11, normal);

    const CleanReport report = clean(data, only(Rule::ZeroLengthWays));

    QVERIFY(!data.ways.contains(10));
    QVERIFY(data.ways.contains(11));
    QCOMPARE(report.waysRemoved, qint64(1));
}

void TstCleaner::duplicateNodesMergedAndRefsRemapped()
{
    OsmData data;
    data.nodes.insert(1, makeNode(1, 39.9, 116.4,
                                  {tag(QStringLiteral("name"), QStringLiteral("测试点"))}));
    data.nodes.insert(5, makeNode(5, 39.9, 116.4,
                                  {tag(QStringLiteral("name"), QStringLiteral("测试点"))})); // 完全重复
    data.nodes.insert(2, makeNode(2, 40.0, 117.0));

    Way way;
    way.id = 10;
    way.nodeIds = {1, 5, 2};
    data.ways.insert(10, way);

    const CleanReport report = clean(data, only(Rule::DuplicateElements));

    QCOMPARE(data.nodes.size(), 2);
    QVERIFY(data.nodes.contains(1)); // 保留 id 最小者
    QVERIFY(!data.nodes.contains(5));
    QCOMPARE(data.ways.value(10).nodeIds, (QVector<qint64>{1, 1, 2})); // 引用已重映射
    QCOMPARE(report.nodesRemoved, qint64(1));
}

void TstCleaner::duplicateWaysMergedAndRelationRemapped()
{
    OsmData data;
    data.nodes.insert(1, makeNode(1, 0.0, 0.0));
    data.nodes.insert(2, makeNode(2, 1.0, 1.0));

    Way first;
    first.id = 10;
    first.nodeIds = {1, 2};
    first.tags = {tag(QStringLiteral("highway"), QStringLiteral("residential"))};
    data.ways.insert(10, first);

    Way duplicate = first; // 同几何、同标签
    duplicate.id = 12;
    data.ways.insert(12, duplicate);

    Relation relation;
    relation.id = 100;
    relation.members = {{RelationMember::Type::Way, 12, QStringLiteral("outer")}};
    data.relations.insert(100, relation);

    const CleanReport report = clean(data, only(Rule::DuplicateElements));

    QCOMPARE(data.ways.size(), 1);
    QVERIFY(data.ways.contains(10));
    QCOMPARE(data.relations.value(100).members.first().ref, qint64(10));
    QCOMPARE(report.waysRemoved, qint64(1));
}

void TstCleaner::invalidMultipolygonRemoved()
{
    OsmData data;
    data.nodes.insert(1, makeNode(1, 0.0, 0.0));
    data.nodes.insert(2, makeNode(2, 1.0, 0.0));
    data.nodes.insert(3, makeNode(3, 1.0, 1.0));
    data.nodes.insert(5, makeNode(5, 2.0, 2.0));

    Way ring; // 闭合：首尾坐标相同
    ring.id = 10;
    ring.nodeIds = {1, 2, 3, 1};
    data.ways.insert(10, ring);

    Way openWay; // 不闭合：首尾坐标不同
    openWay.id = 11;
    openWay.nodeIds = {1, 2, 3, 5};
    data.ways.insert(11, openWay);

    Relation good;
    good.id = 100;
    good.tags = multipolygonTags();
    good.members = {{RelationMember::Type::Way, 10, QStringLiteral("outer")}};
    data.relations.insert(100, good);

    Relation unclosed;
    unclosed.id = 101;
    unclosed.tags = multipolygonTags();
    unclosed.members = {{RelationMember::Type::Way, 11, QStringLiteral("outer")}};
    data.relations.insert(101, unclosed);

    Relation badRole;
    badRole.id = 102;
    badRole.tags = multipolygonTags();
    badRole.members = {{RelationMember::Type::Way, 10, QStringLiteral("bogus")}};
    data.relations.insert(102, badRole);

    Relation nodeMember; // multipolygon 的成员必须是 way
    nodeMember.id = 103;
    nodeMember.tags = multipolygonTags();
    nodeMember.members = {{RelationMember::Type::Node, 1, QStringLiteral("outer")}};
    data.relations.insert(103, nodeMember);

    Relation empty; // 无成员
    empty.id = 104;
    empty.tags = multipolygonTags();
    data.relations.insert(104, empty);

    Relation notMultipolygon; // 非 multipolygon 不受此规则约束
    notMultipolygon.id = 105;
    notMultipolygon.tags = {tag(QStringLiteral("type"), QStringLiteral("route"))};
    notMultipolygon.members = {{RelationMember::Type::Node, 1, QStringLiteral("stop")}};
    data.relations.insert(105, notMultipolygon);

    const CleanReport report = clean(data, only(Rule::Multipolygon));

    QVERIFY(data.relations.contains(100));
    QVERIFY(!data.relations.contains(101));
    QVERIFY(!data.relations.contains(102));
    QVERIFY(!data.relations.contains(103));
    QVERIFY(!data.relations.contains(104));
    QVERIFY(data.relations.contains(105));
    QCOMPARE(report.relationsRemoved, qint64(4));
}

void TstCleaner::dirtyTagValuesRemoved()
{
    const QString withControlChar = QStringLiteral("带") + QChar(0x01) + QStringLiteral("控制字符");
    const QString tooLong(kMaxTagValueLength + 1, QLatin1Char('x'));

    OsmData data;
    data.nodes.insert(1, makeNode(1, 0.0, 0.0,
                                  {tag(QStringLiteral("name"), QStringLiteral("正常值")),
                                   tag(QStringLiteral("bad"), withControlChar),
                                   tag(QStringLiteral("long"), tooLong)}));

    const CleanReport report = clean(data, only(Rule::DirtyTagValues));

    const QVector<Tag> &tags = data.nodes.value(1).tags;
    QCOMPARE(tags.size(), 1);
    QCOMPARE(tags.first().key, QStringLiteral("name"));
    QCOMPARE(report.tagsRemoved, qint64(2));
}

void TstCleaner::cleanDataUnchangedByAllRules()
{
    OsmData data;
    data.nodes.insert(1, makeNode(1, 0.0, 0.0));
    data.nodes.insert(2, makeNode(2, 1.0, 0.0));
    data.nodes.insert(3, makeNode(3, 1.0, 1.0));

    Way ring;
    ring.id = 10;
    ring.nodeIds = {1, 2, 3, 1};
    ring.tags = {tag(QStringLiteral("building"), QStringLiteral("yes"))};
    data.ways.insert(10, ring);

    Relation relation;
    relation.id = 100;
    relation.tags = multipolygonTags();
    relation.members = {{RelationMember::Type::Way, 10, QStringLiteral("outer")}};
    data.relations.insert(100, relation);

    const CleanReport report = clean(data, kAllRules);

    QCOMPARE(data.nodes.size(), 3);
    QCOMPARE(data.ways.size(), 1);
    QCOMPARE(data.relations.size(), 1);
    QCOMPARE(report.nodesRemoved, qint64(0));
    QCOMPARE(report.waysRemoved, qint64(0));
    QCOMPARE(report.relationsRemoved, qint64(0));
    QCOMPARE(report.nodeRefsRemoved, qint64(0));
    QCOMPARE(report.membersRemoved, qint64(0));
    QCOMPARE(report.tagsRemoved, qint64(0));
}

void TstCleaner::onlySelectedRuleRuns()
{
    OsmData data;
    data.nodes.insert(1, makeNode(1, 999.0, 116.4)); // 坐标越界，但本用例只启用标签清理
    data.nodes.insert(2, makeNode(2, 0.0, 0.0,
                                  {tag(QStringLiteral("  key  "), QStringLiteral("  value  "))}));

    const CleanReport report = clean(data, only(Rule::TagCleanup));

    QCOMPARE(report.nodesRemoved, qint64(0));
    QVERIFY(data.nodes.contains(1)); // 越界节点未被删除
    QCOMPARE(data.nodes.value(2).tags.first().key, QStringLiteral("key"));
    QCOMPARE(data.nodes.value(2).tags.first().value, QStringLiteral("value"));
}

QTEST_APPLESS_MAIN(TstCleaner)
#include "tst_cleaner.moc"
