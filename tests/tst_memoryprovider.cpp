// ============================================================================
// tst_memoryprovider.cpp —— MemoryDataProvider 单元测试
// 覆盖：schema/CRS 元数据、增删改的批量原子性、id 分配、流式读取的过滤/
//       限量/属性子集/去几何、事务回滚、dataChanged 信号、URI 解析。
// 几何相关用例用 OSM_WB_HAVE_GEOS 守卫（无 GEOS 时 Geometry 为桩）。
// ============================================================================

#include "io/provider/DataSourceURI.h"
#include "io/provider/MemoryDataProvider.h"

#include <QtTest>

using namespace core;

namespace {

Fields makeFields()
{
    Fields fields;
    fields.append(Field(QStringLiteral("name"), FieldType::String));
    fields.append(Field(QStringLiteral("lanes"), FieldType::Int32));
    return fields;
}

Feature makeFeature(const QString &name, int lanes)
{
    Feature f;
    f.setAttributes({name, lanes});
    return f;
}

QVector<Feature> collect(FeatureIterator &it, QString *error = nullptr)
{
    QVector<Feature> out;
    Feature f;
    while (it.nextFeature(f))
        out.append(f);
    if (error)
        *error = it.lastError();
    return out;
}

} // namespace

class TestMemoryProvider : public QObject
{
    Q_OBJECT

private slots:
    void metadata();
    void addAssignsIds();
    void addValidationIsAtomic();
    void nullFromEmptyString();
    void filterByFids();
    void limit();
    void subsetOfAttributes();
    void changeAttributes();
    void changeAttributesIsAtomic();
    void changeGeometry();
    void deleteFeatures();
    void deleteIsAtomic();
    void transactions();
    void dataChangedSignal();
    void closedProvider();
    void fromUri();
    void fromUriErrors();
#ifdef OSM_WB_HAVE_GEOS
    void extent();
    void spatialFilter();
    void noGeometry();
#endif
};

void TestMemoryProvider::metadata()
{
    MemoryDataProvider provider(makeFields(), CoordinateReferenceSystem::fromAuthId(
                                                 QStringLiteral("EPSG:4326")),
                                WkbType::LineString);
    QCOMPARE(provider.name(), QStringLiteral("memory"));
    QCOMPARE(provider.fields().count(), 2);
    QCOMPARE(provider.crs().authId(), QStringLiteral("EPSG:4326"));
    QCOMPARE(provider.wkbType(), WkbType::LineString);
    QVERIFY(provider.isValid());
    QVERIFY(provider.capabilities().testFlag(DataProviderCapability::Read));
    QVERIFY(provider.capabilities().testFlag(DataProviderCapability::Transactions));
    QCOMPARE(provider.featureCount(), qint64(0));
    QVERIFY(provider.extent().isNull());
}

void TestMemoryProvider::addAssignsIds()
{
    MemoryDataProvider provider(makeFields());
    QVector<Feature> batch{makeFeature(QStringLiteral("a"), 1),
                           makeFeature(QStringLiteral("b"), 2)};
    QVERIFY(provider.addFeatures(batch));
    QCOMPARE(batch.at(0).id(), FeatureId(1));
    QCOMPARE(batch.at(1).id(), FeatureId(2));
    QCOMPARE(provider.featureCount(), qint64(2));

    QVector<Feature> more{makeFeature(QStringLiteral("c"), 3)};
    QVERIFY(provider.addFeatures(more));
    QCOMPARE(more.at(0).id(), FeatureId(3));   // 单调递增
}

void TestMemoryProvider::addValidationIsAtomic()
{
    MemoryDataProvider provider(makeFields());
    QVector<Feature> first{makeFeature(QStringLiteral("ok"), 1)};
    QVERIFY(provider.addFeatures(first));

    // 第二个要素的 lanes 无法转成 Int32：整批失败，第一个也不落库
    QVector<Feature> batch{makeFeature(QStringLiteral("new"), 2),
                           makeFeature(QStringLiteral("bad"), 0)};
    batch[1].setAttribute(1, QStringLiteral("not-a-number"));
    QVERIFY(!provider.addFeatures(batch));
    QVERIFY(!provider.lastError().isEmpty());
    QCOMPARE(provider.featureCount(), qint64(1));

    // 属性数量超过字段数也拒绝
    Feature extra;
    extra.setAttributes({QStringLiteral("x"), 1, QStringLiteral("surplus")});
    QVector<Feature> over{extra};
    QVERIFY(!provider.addFeatures(over));
    QCOMPARE(provider.featureCount(), qint64(1));
}

void TestMemoryProvider::nullFromEmptyString()
{
    MemoryDataProvider provider(makeFields());
    Feature f;
    f.setAttributes({QString(), QVariant()});   // 空串与无效值都是 NULL
    QVector<Feature> batch{f};
    QVERIFY(provider.addFeatures(batch));

    Feature out;
    FeatureIterator it = provider.getFeatures();
    QVERIFY(it.nextFeature(out));
    QVERIFY(!out.attribute(0).isValid());
    QVERIFY(!out.attribute(1).isValid());
}

void TestMemoryProvider::filterByFids()
{
    MemoryDataProvider provider(makeFields());
    QVector<Feature> batch{makeFeature(QStringLiteral("a"), 1),
                           makeFeature(QStringLiteral("b"), 2),
                           makeFeature(QStringLiteral("c"), 3)};
    QVERIFY(provider.addFeatures(batch));

    FeatureRequest request;
    request.setFilterFids({FeatureId(3), FeatureId(1)});
    FeatureIterator it = provider.getFeatures(request);
    QString error;
    const QVector<Feature> got = collect(it, &error);
    QVERIFY(error.isEmpty());
    QCOMPARE(got.size(), 2);
    // 输出顺序按存储顺序，不按请求里的 fid 顺序
    QCOMPARE(got.at(0).id(), FeatureId(1));
    QCOMPARE(got.at(1).id(), FeatureId(3));
}

void TestMemoryProvider::limit()
{
    MemoryDataProvider provider(makeFields());
    QVector<Feature> batch{makeFeature(QStringLiteral("a"), 1),
                           makeFeature(QStringLiteral("b"), 2),
                           makeFeature(QStringLiteral("c"), 3)};
    QVERIFY(provider.addFeatures(batch));

    FeatureRequest request;
    request.setLimit(2);
    FeatureIterator it = provider.getFeatures(request);
    QCOMPARE(collect(it).size(), 2);

    request.setLimit(0);
    FeatureIterator none = provider.getFeatures(request);
    Feature unused;
    QVERIFY(!none.nextFeature(unused));

    request.setLimit(-1);   // 不限
    FeatureIterator all = provider.getFeatures(request);
    QCOMPARE(collect(all).size(), 3);
}

void TestMemoryProvider::subsetOfAttributes()
{
    MemoryDataProvider provider(makeFields());
    QVector<Feature> batch{makeFeature(QStringLiteral("a"), 1)};
    QVERIFY(provider.addFeatures(batch));

    FeatureRequest request;
    request.setSubsetOfAttributes({1});
    FeatureIterator it = provider.getFeatures(request);
    Feature out;
    QVERIFY(it.nextFeature(out));
    QVERIFY(!out.attribute(0).isValid());
    QCOMPARE(out.attribute(1).toInt(), 1);
}

void TestMemoryProvider::changeAttributes()
{
    MemoryDataProvider provider(makeFields());
    QVector<Feature> batch{makeFeature(QStringLiteral("a"), 1)};
    QVERIFY(provider.addFeatures(batch));

    QHash<FeatureId, QHash<int, QVariant>> changes;
    changes.insert(FeatureId(1), {{0, QStringLiteral("renamed")}, {1, 4}});
    QVERIFY(provider.changeAttributeValues(changes));

    Feature out;
    FeatureIterator it = provider.getFeatures();
    QVERIFY(it.nextFeature(out));
    QCOMPARE(out.attribute(0).toString(), QStringLiteral("renamed"));
    QCOMPARE(out.attribute(1).toInt(), 4);

    // 空改动是成功 no-op
    QVERIFY(provider.changeAttributeValues({}));
}

void TestMemoryProvider::changeAttributesIsAtomic()
{
    MemoryDataProvider provider(makeFields());
    QVector<Feature> batch{makeFeature(QStringLiteral("a"), 1)};
    QVERIFY(provider.addFeatures(batch));

    QHash<FeatureId, QHash<int, QVariant>> changes;
    changes.insert(FeatureId(1), {{0, QStringLiteral("changed")}});
    changes.insert(FeatureId(999), {{0, QStringLiteral("ghost")}});
    QVERIFY(!provider.changeAttributeValues(changes));
    QVERIFY(!provider.lastError().isEmpty());

    Feature out;
    FeatureIterator it = provider.getFeatures();
    QVERIFY(it.nextFeature(out));
    QCOMPARE(out.attribute(0).toString(), QStringLiteral("a"));   // 未被改动

    changes.clear();
    changes.insert(FeatureId(1), {{5, QStringLiteral("oob")}});
    QVERIFY(!provider.changeAttributeValues(changes));
}

void TestMemoryProvider::changeGeometry()
{
    MemoryDataProvider provider(makeFields());
    QVector<Feature> batch{makeFeature(QStringLiteral("a"), 1)};
    QVERIFY(provider.addFeatures(batch));

    QHash<FeatureId, Geometry> geometries;
    geometries.insert(FeatureId(1), Geometry());
    QVERIFY(provider.changeGeometryValues(geometries));
    QVERIFY(provider.changeGeometryValues({}));

    geometries.clear();
    geometries.insert(FeatureId(999), Geometry());
    QVERIFY(!provider.changeGeometryValues(geometries));
}

void TestMemoryProvider::deleteFeatures()
{
    MemoryDataProvider provider(makeFields());
    QVector<Feature> batch{makeFeature(QStringLiteral("a"), 1),
                           makeFeature(QStringLiteral("b"), 2),
                           makeFeature(QStringLiteral("c"), 3)};
    QVERIFY(provider.addFeatures(batch));
    QVERIFY(provider.deleteFeatures({FeatureId(2)}));
    QCOMPARE(provider.featureCount(), qint64(2));

    FeatureIterator it = provider.getFeatures();
    const QVector<Feature> got = collect(it);
    QCOMPARE(got.size(), 2);
    QCOMPARE(got.at(0).id(), FeatureId(1));
    QCOMPARE(got.at(1).id(), FeatureId(3));

    QVERIFY(provider.deleteFeatures({}));   // 空操作
}

void TestMemoryProvider::deleteIsAtomic()
{
    MemoryDataProvider provider(makeFields());
    QVector<Feature> batch{makeFeature(QStringLiteral("a"), 1),
                           makeFeature(QStringLiteral("b"), 2)};
    QVERIFY(provider.addFeatures(batch));

    QVERIFY(!provider.deleteFeatures({FeatureId(1), FeatureId(999)}));
    QCOMPARE(provider.featureCount(), qint64(2));   // 一条都没删
}

void TestMemoryProvider::transactions()
{
    MemoryDataProvider provider(makeFields());
    QVector<Feature> batch{makeFeature(QStringLiteral("a"), 1)};
    QVERIFY(provider.addFeatures(batch));

    QVERIFY(provider.beginTransaction());
    QVERIFY(provider.inTransaction());
    QVERIFY(!provider.beginTransaction());   // 不支持嵌套
    QVERIFY(!provider.lastError().isEmpty());

    QVector<Feature> extra{makeFeature(QStringLiteral("b"), 2)};
    QVERIFY(provider.addFeatures(extra));
    QCOMPARE(provider.featureCount(), qint64(2));

    QVERIFY(provider.rollbackTransaction());
    QVERIFY(!provider.inTransaction());
    QCOMPARE(provider.featureCount(), qint64(1));

    Feature f;
    FeatureIterator it = provider.getFeatures();
    QVERIFY(it.nextFeature(f));
    QCOMPARE(f.attribute(0).toString(), QStringLiteral("a"));

    // commit 保留改动
    QVERIFY(provider.beginTransaction());
    QVERIFY(provider.deleteFeatures({FeatureId(1)}));
    QVERIFY(provider.commitTransaction());
    QCOMPARE(provider.featureCount(), qint64(0));

    // 没有事务时的提交/回滚失败
    QVERIFY(!provider.commitTransaction());
    QVERIFY(!provider.rollbackTransaction());
}

void TestMemoryProvider::dataChangedSignal()
{
    MemoryDataProvider provider(makeFields());
    QSignalSpy spy(&provider, &DataProvider::dataChanged);

    QVector<Feature> batch{makeFeature(QStringLiteral("a"), 1)};
    QVERIFY(provider.addFeatures(batch));
    QCOMPARE(spy.count(), 1);

    QVERIFY(provider.changeAttributeValues({{FeatureId(1), {{0, QStringLiteral("x")}}}}));
    QCOMPARE(spy.count(), 2);

    QHash<FeatureId, Geometry> geometries;
    geometries.insert(FeatureId(1), Geometry());
    QVERIFY(provider.changeGeometryValues(geometries));
    QCOMPARE(spy.count(), 3);

    QVERIFY(provider.deleteFeatures({FeatureId(1)}));
    QCOMPARE(spy.count(), 4);

    QVERIFY(provider.rollbackTransaction() == false);   // 无事务，不发信号
    QCOMPARE(spy.count(), 4);
}

void TestMemoryProvider::closedProvider()
{
    MemoryDataProvider provider(makeFields());
    QVector<Feature> batch{makeFeature(QStringLiteral("a"), 1)};
    QVERIFY(provider.addFeatures(batch));
    provider.close();
    QVERIFY(!provider.isValid());
    QCOMPARE(provider.featureCount(), -1);
    QVERIFY(!provider.lastError().isEmpty());
    QVERIFY(provider.addFeatures(batch) == false);
    QVERIFY(!provider.beginTransaction());

    FeatureIterator it = provider.getFeatures();
    QVERIFY(!it.isValid());
    QVERIFY(!it.lastError().isEmpty());
    Feature out;
    QVERIFY(!it.nextFeature(out));
}

void TestMemoryProvider::fromUri()
{
    QString error;
    const DataSourceURI uri(QStringLiteral(
        "memory:?crs=EPSG%3A4326&geometry=LineString"
        "&field=name:String&field=lanes:Int32:4&field=weight:Double:10:2"));
    auto provider = MemoryDataProvider::fromUri(uri, &error);
    QVERIFY2(provider, qPrintable(error));
    QCOMPARE(provider->fields().count(), 3);
    QCOMPARE(provider->fields().at(0).name(), QStringLiteral("name"));
    QCOMPARE(provider->fields().at(0).type(), FieldType::String);
    QCOMPARE(provider->fields().at(1).type(), FieldType::Int32);
    QCOMPARE(provider->fields().at(1).length(), 4);
    QCOMPARE(provider->fields().at(2).type(), FieldType::Double);
    QCOMPARE(provider->fields().at(2).precision(), 2);
    QCOMPARE(provider->crs().authId(), QStringLiteral("EPSG:4326"));
    QCOMPARE(provider->wkbType(), WkbType::LineString);
}

void TestMemoryProvider::fromUriErrors()
{
    QString error;
    QVERIFY(!MemoryDataProvider::fromUri(
        DataSourceURI(QStringLiteral("memory:?field=bad")), &error));
    QVERIFY(!error.isEmpty());

    error.clear();
    QVERIFY(!MemoryDataProvider::fromUri(
        DataSourceURI(QStringLiteral("memory:?field=a:NoSuchType")), &error));
    QVERIFY(error.contains(QStringLiteral("NoSuchType")));

    error.clear();
    QVERIFY(!MemoryDataProvider::fromUri(
        DataSourceURI(QStringLiteral("memory:?field=a:Int32&field=a:String")), &error));
    QVERIFY(!error.isEmpty());

    error.clear();
    QVERIFY(!MemoryDataProvider::fromUri(
        DataSourceURI(QStringLiteral("memory:?geometry=Nothing")), &error));
    QVERIFY(!error.isEmpty());

    error.clear();
    QVERIFY(!MemoryDataProvider::fromUri(
        DataSourceURI(QStringLiteral("memory:?crs=not-a-crs")), &error));
    QVERIFY(!error.isEmpty());

    // 空 URI 是合法的空内存图层
    error.clear();
    auto empty = MemoryDataProvider::fromUri(DataSourceURI(), &error);
    QVERIFY(empty);
    QVERIFY(error.isEmpty());
    QCOMPARE(empty->fields().count(), 0);
    QCOMPARE(empty->wkbType(), WkbType::Unknown);
}

#ifdef OSM_WB_HAVE_GEOS
void TestMemoryProvider::extent()
{
    MemoryDataProvider provider(makeFields());
    Feature a = makeFeature(QStringLiteral("a"), 1);
    a.setGeometry(Geometry::fromWkt(QStringLiteral("LINESTRING (0 0, 2 4)")));
    Feature b = makeFeature(QStringLiteral("b"), 2);
    b.setGeometry(Geometry::fromWkt(QStringLiteral("POINT (-3 10)")));
    QVector<Feature> batch{a, b};
    QVERIFY(provider.addFeatures(batch));

    const QRectF box = provider.extent();
    QCOMPARE(box.left(), -3.0);
    QCOMPARE(box.top(), 0.0);
    QCOMPARE(box.right(), 2.0);
    QCOMPARE(box.bottom(), 10.0);
}

void TestMemoryProvider::spatialFilter()
{
    MemoryDataProvider provider(makeFields());
    Feature a = makeFeature(QStringLiteral("a"), 1);
    a.setGeometry(Geometry::fromWkt(QStringLiteral("LINESTRING (0 0, 1 1)")));
    Feature b = makeFeature(QStringLiteral("b"), 2);
    b.setGeometry(Geometry::fromWkt(QStringLiteral("LINESTRING (10 10, 11 11)")));
    QVector<Feature> batch{a, b};
    QVERIFY(provider.addFeatures(batch));

    FeatureRequest request;
    request.setFilterRect(QRectF(0, 0, 2, 2));
    FeatureIterator it = provider.getFeatures(request);
    const QVector<Feature> got = collect(it);
    QCOMPARE(got.size(), 1);
    QCOMPARE(got.at(0).id(), FeatureId(1));

    // 无几何的要素不参与空间过滤
    QVector<Feature> noGeom{makeFeature(QStringLiteral("c"), 3)};
    QVERIFY(provider.addFeatures(noGeom));
    FeatureIterator again = provider.getFeatures(request);
    QCOMPARE(collect(again).size(), 1);
}

void TestMemoryProvider::noGeometry()
{
    MemoryDataProvider provider(makeFields());
    Feature a = makeFeature(QStringLiteral("a"), 1);
    a.setGeometry(Geometry::fromWkt(QStringLiteral("POINT (1 2)")));
    QVector<Feature> batch{a};
    QVERIFY(provider.addFeatures(batch));

    FeatureRequest request;
    request.setNoGeometry(true);
    FeatureIterator it = provider.getFeatures(request);
    Feature out;
    QVERIFY(it.nextFeature(out));
    QVERIFY(!out.hasGeometry());
    QCOMPARE(out.attribute(0).toString(), QStringLiteral("a"));
}
#endif

QTEST_MAIN(TestMemoryProvider)
#include "tst_memoryprovider.moc"
