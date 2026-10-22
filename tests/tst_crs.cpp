// ============================================================================
// tst_crs.cpp —— core::CoordinateReferenceSystem 单元测试
// 覆盖：默认无效、authId 解析与规范化、EPSG 码构造、数值提取、相等/哈希、
//       QVariant 往返。
// ============================================================================

#include "data/geometry/CoordinateReferenceSystem.h"

#include <QtTest>

class TestCrs : public QObject
{
    Q_OBJECT

private slots:
    void defaultInvalid();
    void parseAuthId();
    void fromEpsgCode();
    void epsgCodeAccess();
    void equalityAndHash();
    void variantRoundTrip();
};

void TestCrs::defaultInvalid()
{
    const core::CoordinateReferenceSystem crs;
    QVERIFY(!crs.isValid());
    QVERIFY(crs.authId().isEmpty());
    QVERIFY(crs.auth().isEmpty());
    QVERIFY(crs.code().isEmpty());
    QCOMPARE(crs.epsgCode(), 0L);
}

void TestCrs::parseAuthId()
{
    const core::CoordinateReferenceSystem wgs84 =
        core::CoordinateReferenceSystem::fromAuthId(QStringLiteral("EPSG:4326"));
    QVERIFY(wgs84.isValid());
    QCOMPARE(wgs84.authId(), QStringLiteral("EPSG:4326"));
    QCOMPARE(wgs84.auth(), QStringLiteral("EPSG"));
    QCOMPARE(wgs84.code(), QStringLiteral("4326"));

    // auth 部分大小写不敏感，规范化为大写；code 保留原样
    QCOMPARE(core::CoordinateReferenceSystem::fromAuthId(QStringLiteral("epsg:4326")),
             wgs84);

    // 首尾空白剥除
    QCOMPARE(core::CoordinateReferenceSystem::fromAuthId(QStringLiteral("  EPSG:4326  ")),
             wgs84);

    // 非法输入一律无效
    QVERIFY(!core::CoordinateReferenceSystem::fromAuthId(QStringLiteral("EPSG4326")).isValid());
    QVERIFY(!core::CoordinateReferenceSystem::fromAuthId(QStringLiteral(":4326")).isValid());
    QVERIFY(!core::CoordinateReferenceSystem::fromAuthId(QStringLiteral("EPSG:")).isValid());
    QVERIFY(!core::CoordinateReferenceSystem::fromAuthId(QString()).isValid());

    // code 含 ':' 允许（特殊 auth），只在第一个 ':' 处切分
    const core::CoordinateReferenceSystem exotic =
        core::CoordinateReferenceSystem::fromAuthId(QStringLiteral("CUSTOM:a:b"));
    QVERIFY(exotic.isValid());
    QCOMPARE(exotic.code(), QStringLiteral("a:b"));
}

void TestCrs::fromEpsgCode()
{
    const core::CoordinateReferenceSystem c = core::CoordinateReferenceSystem::fromEpsgCode(4326);
    QCOMPARE(c, core::CoordinateReferenceSystem::fromAuthId(QStringLiteral("EPSG:4326")));
    QCOMPARE(c.epsgCode(), 4326L);
    QCOMPARE(core::CoordinateReferenceSystem::fromEpsgCode(3857).code(),
             QStringLiteral("3857"));
}

void TestCrs::epsgCodeAccess()
{
    QCOMPARE(core::CoordinateReferenceSystem::fromAuthId(
                 QStringLiteral("ESRI:102100")).epsgCode(), 0L);
    QCOMPARE(core::CoordinateReferenceSystem::fromAuthId(
                 QStringLiteral("EPSG:CRS84")).epsgCode(), 0L);   // code 非纯数字
}

void TestCrs::equalityAndHash()
{
    const core::CoordinateReferenceSystem a =
        core::CoordinateReferenceSystem::fromAuthId(QStringLiteral("EPSG:4326"));
    const core::CoordinateReferenceSystem b =
        core::CoordinateReferenceSystem::fromAuthId(QStringLiteral("epsg:4326"));
    QVERIFY(a == b);
    QVERIFY(a != core::CoordinateReferenceSystem::fromAuthId(QStringLiteral("EPSG:3857")));
    QVERIFY(core::CoordinateReferenceSystem() == core::CoordinateReferenceSystem());

    QSet<core::CoordinateReferenceSystem> set;
    set.insert(a);
    set.insert(b);
    set.insert(core::CoordinateReferenceSystem::fromAuthId(QStringLiteral("EPSG:3857")));
    QCOMPARE(set.size(), 2);   // a 与 b 规范化后同键

    QHash<core::CoordinateReferenceSystem, QString> map;
    map.insert(a, QStringLiteral("WGS84"));
    QCOMPARE(map.value(b), QStringLiteral("WGS84"));
}

void TestCrs::variantRoundTrip()
{
    const core::CoordinateReferenceSystem src =
        core::CoordinateReferenceSystem::fromEpsgCode(3857);
    const QVariant v = QVariant::fromValue(src);
    QVERIFY(v.isValid());
    QCOMPARE(v.value<core::CoordinateReferenceSystem>(), src);
}

QTEST_GUILESS_MAIN(TestCrs)
#include "tst_crs.moc"
