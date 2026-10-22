// ============================================================================
// tst_featureid.cpp —— core::FeatureId 单元测试
// 覆盖：默认值/取值、null 与 new 语义、比较、qHash、QVariant 往返。
// ============================================================================

#include "data/feature/FeatureId.h"

#include <QtTest>

class TestFeatureId : public QObject
{
    Q_OBJECT

private slots:
    void defaultValue();
    void valueAccess();
    void nullAndNew();
    void comparison();
    void hashUsage();
    void variantRoundTrip();
};

void TestFeatureId::defaultValue()
{
    const core::FeatureId id;
    QVERIFY(id.isNull());
    QVERIFY(!id.isNew());
    QCOMPARE(id.value(), core::FeatureId::kNullId);
}

void TestFeatureId::valueAccess()
{
    const core::FeatureId id(42);
    QCOMPARE(id.value(), qint64(42));
    static_assert(core::FeatureId(3).value() == 3, "constexpr 取值失效");
}

void TestFeatureId::nullAndNew()
{
    // 正式 id（>= 0）
    QVERIFY(!core::FeatureId(0).isNull());
    QVERIFY(!core::FeatureId(0).isNew());
    // 临时新要素 id（< kNullId）
    QVERIFY(core::FeatureId(-2).isNew());
    QVERIFY(!core::FeatureId(-2).isNull());
    // kNullId 不算"新要素"（与 QGIS FID_IS_NEW(-1)=true 的差异，见 FeatureId.h）
    QVERIFY(!core::FeatureId(-1).isNew());
    QVERIFY(core::FeatureId(-1).isNull());
}

void TestFeatureId::comparison()
{
    QVERIFY(core::FeatureId(1) == core::FeatureId(1));
    QVERIFY(core::FeatureId(1) != core::FeatureId(2));
    QVERIFY(core::FeatureId(1) < core::FeatureId(2));
    QVERIFY(core::FeatureId(2) > core::FeatureId(1));
    QVERIFY(core::FeatureId(2) >= core::FeatureId(2));
    QVERIFY(core::FeatureId(1) <= core::FeatureId(1));
}

void TestFeatureId::hashUsage()
{
    QSet<core::FeatureId> set;
    set.insert(core::FeatureId(1));
    set.insert(core::FeatureId(1));
    set.insert(core::FeatureId(2));
    QCOMPARE(set.size(), 2);

    QHash<core::FeatureId, QString> map;
    map.insert(core::FeatureId(1), QStringLiteral("a"));
    map.insert(core::FeatureId(2), QStringLiteral("b"));
    QCOMPARE(map.value(core::FeatureId(1)), QStringLiteral("a"));
    QCOMPARE(map.value(core::FeatureId(2)), QStringLiteral("b"));
}

void TestFeatureId::variantRoundTrip()
{
    const core::FeatureId src(12345);
    const QVariant v = QVariant::fromValue(src);
    QVERIFY(v.isValid());
    QVERIFY(v.canConvert<core::FeatureId>());
    QCOMPARE(v.value<core::FeatureId>(), src);
}

QTEST_GUILESS_MAIN(TestFeatureId)
#include "tst_featureid.moc"
