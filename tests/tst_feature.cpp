// ============================================================================
// tst_feature.cpp —— core::Feature 单元测试
// 覆盖：默认值、id、属性按索引/名称访问、越界语义、深拷贝、相等性、
//       QVariant 往返；几何相关用 GEOS 宏守卫（装 GEOS 后自动启用）。
// ============================================================================

#include "data/feature/Feature.h"
#include "data/feature/Fields.h"

#include <QtTest>

class TestFeature : public QObject
{
    Q_OBJECT

private slots:
    void defaultValue();
    void idAccess();
    void attributeByIndex();
    void attributeByName();
    void setAttributeResize();
    void copyIndependence();
    void equality();
    void variantRoundTrip();
#ifdef OSM_WB_HAVE_GEOS
    void geometryValueSemantics();
    void geometryEquality();
#endif
};

void TestFeature::defaultValue()
{
    const core::Feature f;
    QVERIFY(!f.isValid());
    QVERIFY(f.id().isNull());
    QVERIFY(!f.hasGeometry());
    QVERIFY(f.attributes().isEmpty());
    QVERIFY(!f.attribute(0).isValid());   // 越界 → NULL
    QVERIFY(!f.attribute(-1).isValid());
}

void TestFeature::idAccess()
{
    core::Feature f;
    f.setId(core::FeatureId(7));
    QVERIFY(f.isValid());
    QCOMPARE(f.id(), core::FeatureId(7));
}

void TestFeature::attributeByIndex()
{
    core::Feature f;
    f.setAttributes({1, QStringLiteral("a")});
    QCOMPARE(f.attribute(0).toInt(), 1);
    QCOMPARE(f.attribute(1).toString(), QStringLiteral("a"));
    QVERIFY(!f.attribute(2).isValid());
}

void TestFeature::attributeByName()
{
    core::Fields fields;
    fields.append(core::Field(QStringLiteral("id"), core::FieldType::Int64));
    fields.append(core::Field(QStringLiteral("name")));

    core::Feature f;
    f.setAttributes({42, QStringLiteral("张三")});
    QCOMPARE(f.attribute(QStringLiteral("id"), fields).toLongLong(), qint64(42));
    QCOMPARE(f.attribute(QStringLiteral("name"), fields).toString(), QStringLiteral("张三"));
    QVERIFY(!f.attribute(QStringLiteral("不存在"), fields).isValid());
}

void TestFeature::setAttributeResize()
{
    core::Feature f;
    f.setAttribute(2, QStringLiteral("x"));   // 越界自动扩充
    QCOMPARE(f.attributes().size(), 3);
    QVERIFY(!f.attribute(0).isValid());       // 中间位置填 NULL
    QVERIFY(!f.attribute(1).isValid());
    QCOMPARE(f.attribute(2).toString(), QStringLiteral("x"));

    f.setAttribute(0, 9);                     // 不扩充，原位覆盖
    QCOMPARE(f.attributes().size(), 3);
    QCOMPARE(f.attribute(0).toInt(), 9);

    f.clearAttributes();
    QVERIFY(f.attributes().isEmpty());
}

void TestFeature::copyIndependence()
{
    core::Feature a;
    a.setId(core::FeatureId(1));
    a.setAttributes({1, 2});

    core::Feature b = a;                      // 深拷贝
    a.setAttribute(0, 999);                   // 改原对象
    a.setId(core::FeatureId(2));

    QCOMPARE(b.attribute(0).toInt(), 1);      // 副本不受影响
    QCOMPARE(b.id(), core::FeatureId(1));
}

void TestFeature::equality()
{
    core::Feature a;
    a.setId(core::FeatureId(1));
    a.setAttributes({QStringLiteral("x")});

    core::Feature b = a;
    QVERIFY(a == b);

    b.setId(core::FeatureId(2));
    QVERIFY(a != b);                          // id 不同

    b = a;
    b.setAttribute(0, QStringLiteral("y"));
    QVERIFY(a != b);                          // 属性不同
}

void TestFeature::variantRoundTrip()
{
    core::Feature src;
    src.setId(core::FeatureId(99));
    src.setAttributes({1, QStringLiteral("a")});

    const QVariant v = QVariant::fromValue(src);
    QVERIFY(v.isValid());
    QVERIFY(v.canConvert<core::Feature>());
    QCOMPARE(v.value<core::Feature>(), src);
}

#ifdef OSM_WB_HAVE_GEOS

void TestFeature::geometryValueSemantics()
{
    core::Feature f;
    QVERIFY(!f.hasGeometry());
    f.setGeometry(core::Geometry::fromWkt(QStringLiteral("POINT (1 1)")));
    QVERIFY(f.hasGeometry());
    QCOMPARE(f.geometry().asWkt(), QStringLiteral("POINT (1 1)"));

    // 深拷贝：副本不随原对象几何替换而变
    core::Feature copy = f;
    f.setGeometry(core::Geometry::fromWkt(QStringLiteral("POINT (2 2)")));
    QCOMPARE(copy.geometry().asWkt(), QStringLiteral("POINT (1 1)"));

    // takeGeometry：move 语义，原要素失去几何
    core::Geometry taken = f.takeGeometry();
    QCOMPARE(taken.asWkt(), QStringLiteral("POINT (2 2)"));
    QVERIFY(!f.hasGeometry());

    f.clearGeometry();
    QVERIFY(!f.hasGeometry());
}

void TestFeature::geometryEquality()
{
    core::Feature a;
    a.setId(core::FeatureId(1));
    a.setGeometry(core::Geometry::fromWkt(QStringLiteral("POINT (1 1)")));

    core::Feature b = a;
    QVERIFY(a == b);   // 几何拓扑相等

    b.setGeometry(core::Geometry::fromWkt(QStringLiteral("POINT (2 2)")));
    QVERIFY(a != b);   // 几何不同 → 不相等（EditBuffer 改几何检测依赖此语义）

    // 同为 null 几何 → 相等
    core::Feature c = a;
    c.clearGeometry();
    core::Feature d;
    d.setId(core::FeatureId(1));
    QVERIFY(c == d);
}

#endif // OSM_WB_HAVE_GEOS

QTEST_GUILESS_MAIN(TestFeature)
#include "tst_feature.moc"
