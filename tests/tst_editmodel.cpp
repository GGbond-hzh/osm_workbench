// ============================================================================
// tst_editmodel.cpp —— 编辑模型单元测试（Qt Test）
// 所属：tests（经 ctest 运行，链接 osm_core）
//
// 作用：覆盖 applyEdit 的三类删除、撤销补丁的往返与重做、以及剪贴板粘贴请求
//      的坐标平移。这些是「右键菜单里的撤销/复制/粘贴/删除」背后的纯逻辑，
//      不依赖界面，因此可以离屏直接断言。
// 思路：用一份手工构造的小数据（闭合建筑 + 共享节点的道路 + 带标签的节点）
//      逐项验证删除的连带效果；补丁往返用「前/后状态是否回到原值」对齐。
// 调用：由 tests/CMakeLists.txt 注册为 ctest 用例；`ctest` 或直接运行
//       tst_editmodel.exe 执行。
// ============================================================================

#include "editmodel.h"

#include <QPointF>
#include <QtTest>

namespace {

// 路径 10：闭合建筑（节点 1-2-3-4）；路径 11：道路（共享节点 1、2）
// 节点 3 只属于路径 10 且没有标签，节点 4 带 amenity 标签。
osm::OsmData sample()
{
    osm::OsmData data;
    data.addNode({1, 30.0, 110.0, {}});
    data.addNode({2, 30.0, 111.0, {}});
    data.addNode({3, 31.0, 111.0, {}});
    data.addNode({4, 31.0, 110.0, {{QStringLiteral("amenity"), QStringLiteral("bench")}}});
    data.addWay({10, {1, 2, 3, 4, 1}, {{QStringLiteral("building"), QStringLiteral("yes")}}});
    data.addWay({11, {1, 2}, {{QStringLiteral("highway"), QStringLiteral("residential")}}});
    data.finalizeBounds();
    return data;
}

bool sameNode(const osm::Node &a, const osm::Node &b)
{
    return a.id == b.id && a.lon == b.lon && a.lat == b.lat
        && a.tags.size() == b.tags.size() && a.timestampMs == b.timestampMs;
}

} // namespace

class TstEditModel : public QObject
{
    Q_OBJECT
private slots:
    void deleteWayKeepsSharedAndTaggedNodes();
    void deleteWayRejectsRelationMember();
    void deleteRelationAndNestedReference();
    void undoRestoresDeletedNodeAndWay();
    void redoReappliesUndoneChange();
    void pasteRequestOffsetsAndAnchors();
    void pasteCreatesIndependentNodes();
};

void TstEditModel::deleteWayKeepsSharedAndTaggedNodes()
{
    const auto source = sample();
    app::EditRequest request;
    request.type = 1;
    request.id = 10;
    request.remove = true;
    const auto result = app::applyEdit(source, request);
    QVERIFY2(result.data, qPrintable(result.error));
    QVERIFY(!result.data->ways.contains(10));
    QVERIFY(result.data->ways.contains(11));
    // 只属于被删路径、无标签的节点一并清理
    QVERIFY(!result.data->nodes.contains(3));
    // 带标签的节点与别的路径共享的节点原地保留
    QVERIFY(result.data->nodes.contains(4));
    QVERIFY(result.data->nodes.contains(1));
    QVERIFY(source.ways.contains(10)); // 入参始终不动
    QCOMPARE(result.data->bounds.maxLat, 31.0);
}

void TstEditModel::deleteWayRejectsRelationMember()
{
    auto source = sample();
    osm::Relation relation;
    relation.id = 20;
    relation.members = {{osm::RelationMember::Type::Way, 10, QStringLiteral("outer")}};
    source.addRelation(relation);
    app::EditRequest request;
    request.type = 1;
    request.id = 10;
    request.remove = true;
    const auto result = app::applyEdit(source, request);
    QVERIFY(!result.data);
    QVERIFY2(result.error.contains(QStringLiteral("20")), qPrintable(result.error));
    QVERIFY(source.relations.contains(20));
}

void TstEditModel::deleteRelationAndNestedReference()
{
    auto source = sample();
    osm::Relation inner;
    inner.id = 20;
    inner.members = {{osm::RelationMember::Type::Way, 10, QStringLiteral("outer")}};
    source.addRelation(inner);
    osm::Relation outer;
    outer.id = 21;
    outer.members = {{osm::RelationMember::Type::Relation, 20, QStringLiteral("subarea")}};
    source.addRelation(outer);

    app::EditRequest request;
    request.type = 2;
    request.id = 20;
    request.remove = true;
    auto nested = app::applyEdit(source, request);
    QVERIFY(!nested.data);
    QVERIFY2(nested.error.contains(QStringLiteral("21")), qPrintable(nested.error));

    request.id = 21;
    const auto removed = app::applyEdit(source, request);
    QVERIFY2(removed.data, qPrintable(removed.error));
    QVERIFY(!removed.data->relations.contains(21));
    QVERIFY(removed.data->relations.contains(20)); // 成员要素不受影响
    QVERIFY(removed.data->ways.contains(10));
}

void TstEditModel::undoRestoresDeletedNodeAndWay()
{
    const auto source = sample();
    app::EditRequest request;
    request.type = 0;
    request.id = 3;
    request.remove = true;
    const auto removed = app::applyEdit(source, request);
    QVERIFY2(removed.data, qPrintable(removed.error));
    QVERIFY(removed.patch);
    QVERIFY(!removed.patch->empty());
    QCOMPARE(removed.data->ways[10].nodeIds, QVector<qint64>({1, 2, 4, 1}));

    const auto undone = app::applyPatch(*removed.data, *removed.patch, false);
    QVERIFY2(undone.data, qPrintable(undone.error));
    QVERIFY(undone.data->nodes.contains(3));
    QCOMPARE(undone.data->ways[10].nodeIds, source.ways[10].nodeIds);
    QCOMPARE(undone.data->nodes.size(), source.nodes.size());
    QCOMPARE(undone.data->bounds.maxLat, source.bounds.maxLat);
}

void TstEditModel::redoReappliesUndoneChange()
{
    const auto source = sample();
    app::EditRequest request;
    request.type = 0;
    request.id = 2;
    request.lon = 112.5;
    request.lat = 30.5;
    request.tags = source.nodes[2].tags;
    const auto moved = app::applyEdit(source, request);
    QVERIFY2(moved.data, qPrintable(moved.error));
    QCOMPARE(moved.data->nodes[2].lon, 112.5);

    const auto undone = app::applyPatch(*moved.data, *moved.patch, false);
    QVERIFY(undone.data);
    QCOMPARE(undone.data->nodes[2].lon, source.nodes[2].lon);
    QVERIFY(sameNode(undone.data->nodes[2], source.nodes[2]));

    const auto redone = app::applyPatch(*undone.data, *moved.patch, true);
    QVERIFY(redone.data);
    QCOMPARE(redone.data->nodes[2].lon, 112.5);
    QCOMPARE(redone.data->nodes[2].lat, 30.5);
}

void TstEditModel::pasteRequestOffsetsAndAnchors()
{
    app::EditClipboard clipboard;
    clipboard.valid = true;
    clipboard.type = 1;
    clipboard.tags = {{QStringLiteral("highway"), QStringLiteral("residential")}};
    clipboard.coordinates = {QPointF(110.0, 30.0), QPointF(111.0, 30.0)};

    // 没有锚点：按粘贴次数错开，两次粘贴的位移不同
    const auto first = app::pasteRequest(clipboard, false, 0, 0, 1);
    const auto second = app::pasteRequest(clipboard, false, 0, 0, 2);
    QCOMPARE(first.type, 1);
    QCOMPARE(first.area, false);
    QCOMPARE(first.tags.size(), 1);
    QCOMPARE(first.coordinates.size(), 2);
    QVERIFY(first.coordinates.first() != clipboard.coordinates.first());
    QVERIFY(first.coordinates.first() != second.coordinates.first());

    // 有锚点：几何中心落在锚点上（右键「粘贴到此处」）
    const auto anchored = app::pasteRequest(clipboard, true, 120.0, 41.0, 1);
    const double centerLon = (anchored.coordinates.first().x() + anchored.coordinates.last().x()) / 2.0;
    const double centerLat = (anchored.coordinates.first().y() + anchored.coordinates.last().y()) / 2.0;
    QCOMPARE(centerLon, 120.0);
    QCOMPARE(centerLat, 41.0);

    // 节点粘贴只用一个经纬度
    app::EditClipboard node;
    node.valid = true;
    node.type = 0;
    node.coordinates = {QPointF(110.0, 30.0)};
    const auto nodeRequest = app::pasteRequest(node, true, 100.0, 20.0, 1);
    QCOMPARE(nodeRequest.type, 0);
    QCOMPARE(nodeRequest.lon, 100.0);
    QCOMPARE(nodeRequest.lat, 20.0);
    QVERIFY(nodeRequest.coordinates.isEmpty());
}

void TstEditModel::pasteCreatesIndependentNodes()
{
    const auto source = sample();
    app::EditClipboard clipboard;
    clipboard.valid = true;
    clipboard.type = 1;
    clipboard.area = true;
    clipboard.tags = {{QStringLiteral("building"), QStringLiteral("yes")}};
    clipboard.coordinates = {QPointF(110.0, 30.0), QPointF(111.0, 30.0), QPointF(111.0, 31.0)};

    const auto request = app::pasteRequest(clipboard, false, 0, 0, 1);
    const auto result = app::applyEdit(source, request);
    QVERIFY2(result.data, qPrintable(result.error));
    QVERIFY(result.id < 0);                       // 新 ID 自动分配为负数
    QCOMPARE(result.data->ways.size(), source.ways.size() + 1);
    QCOMPARE(result.data->nodes.size(), source.nodes.size() + 3);
    QVERIFY(result.data->nodes.contains(1));      // 原节点未被复用，也未被改动
    const auto &pasted = result.data->ways[result.id];
    QVERIFY(pasted.nodeIds.first() == pasted.nodeIds.last()); // 面自动闭合
    QVERIFY(pasted.nodeIds.first() < 0);
    bool areaTag = false;
    for (const auto &tag : pasted.tags)
        if (tag.key == QLatin1String("area")) areaTag = tag.value == QLatin1String("yes");
    QVERIFY(areaTag);
    QVERIFY(source.ways.size() == 2);
}

QTEST_MAIN(TstEditModel)
#include "tst_editmodel.moc"
