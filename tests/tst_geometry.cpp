// ============================================================================
// tst_geometry.cpp —— core::Geometry 单元测试（需 GEOS，装好后自动启用）
// 覆盖：null/empty 语义、WKT/WKB/GeoJSON 往返、工厂错误路径、拓扑谓词、
//       构造运算、度量、深拷贝/移动、值相等、包围盒、类型识别。
// ============================================================================

#include "data/geometry/Geometry.h"

#include <QtTest>

class TestGeometry : public QObject
{
    Q_OBJECT

private slots:
    void nullVsEmpty();
    void wktRoundTrip();
    void wkbRoundTrip();
    void geoJsonRoundTrip();
    void factoryErrors();
    void predicates();
    void operations();
    void measures();
    void copyIndependence();
    void moveSemantics();
    void valueEquality();
    void boundingBox();
    void wkbTypeDetection();
};

void TestGeometry::nullVsEmpty()
{
    core::Geometry g;
    QVERIFY(g.isNull());
    QVERIFY(g.isEmpty());          // null 视为 empty（与 QGIS 一致）

    const core::Geometry empty = core::Geometry::fromWkt(QStringLiteral("POINT EMPTY"));
    QVERIFY(!empty.isNull());      // 持有几何
    QVERIFY(empty.isEmpty());      // 但为空

    const core::Geometry p = core::Geometry::fromWkt(QStringLiteral("POINT (1 1)"));
    QVERIFY(!p.isNull());
    QVERIFY(!p.isEmpty());
}

void TestGeometry::wktRoundTrip()
{
    const char *wkts[] = {
        "POINT (1 1)",
        "LINESTRING (0 0, 3 4)",
        "POLYGON ((0 0, 10 0, 10 10, 0 10, 0 0))",
        "POLYGON ((0 0, 10 0, 10 10, 0 10, 0 0), (2 2, 4 2, 4 4, 2 4, 2 2))",
        "MULTIPOINT ((1 1), (2 2))",
        "MULTIPOLYGON (((0 0, 5 0, 5 5, 0 5, 0 0)))",
    };
    for (const char *wkt : wkts) {
        QString error;
        const core::Geometry g = core::Geometry::fromWkt(QString::fromLatin1(wkt), &error);
        QVERIFY2(!g.isNull(), qPrintable(error));
        // 再解析一遍 asWkt 的输出，按拓扑相等比较（字符串本身以 GEOS 规范形式为准）
        const core::Geometry again = core::Geometry::fromWkt(g.asWkt());
        QVERIFY(!again.isNull());
        QVERIFY(g == again);
    }
}

void TestGeometry::wkbRoundTrip()
{
    const core::Geometry src =
        core::Geometry::fromWkt(QStringLiteral("POLYGON ((0 0, 10 0, 10 10, 0 10, 0 0))"));
    const QByteArray wkb = src.asWkb();
    QVERIFY(!wkb.isEmpty());

    QString error;
    const core::Geometry back = core::Geometry::fromWkb(wkb, &error);
    QVERIFY2(!back.isNull(), qPrintable(error));
    QVERIFY(src == back);

    QVERIFY(core::Geometry::fromWkb(QByteArrayLiteral("junk")).isNull());
    QVERIFY(core::Geometry().asWkb().isEmpty());
}

void TestGeometry::geoJsonRoundTrip()
{
    const core::Geometry src =
        core::Geometry::fromWkt(QStringLiteral("LINESTRING (0 0, 3 4)"));
    const QString json = src.asGeoJson();
    QVERIFY(!json.isEmpty());

    QString error;
    const core::Geometry back = core::Geometry::fromGeoJson(json, &error);
    QVERIFY2(!back.isNull(), qPrintable(error));
    QVERIFY(src == back);
}

void TestGeometry::factoryErrors()
{
    QString error;
    QVERIFY(core::Geometry::fromWkt(QStringLiteral("这不是 WKT"), &error).isNull());
    QVERIFY(!error.isEmpty());

    error.clear();
    QVERIFY(core::Geometry::fromGeoJson(QStringLiteral("{bad json"), &error).isNull());
    QVERIFY(!error.isEmpty());

    QVERIFY(core::Geometry().asWkt().isEmpty());
    QVERIFY(core::Geometry().asGeoJson().isEmpty());
}

void TestGeometry::predicates()
{
    const core::Geometry boxA =
        core::Geometry::fromWkt(QStringLiteral("POLYGON ((0 0, 10 0, 10 10, 0 10, 0 0))"));
    const core::Geometry boxB =
        core::Geometry::fromWkt(QStringLiteral("POLYGON ((5 5, 15 5, 15 15, 5 15, 5 5))"));
    const core::Geometry boxC =
        core::Geometry::fromWkt(QStringLiteral("POLYGON ((20 20, 25 20, 25 25, 20 25, 20 20))"));
    const core::Geometry inner =
        core::Geometry::fromWkt(QStringLiteral("POLYGON ((1 1, 3 1, 3 3, 1 3, 1 1))"));

    QVERIFY(boxA.intersects(boxB));
    QVERIFY(boxA.contains(inner));
    QVERIFY(!boxA.contains(boxB));
    QVERIFY(boxA.disjoint(boxC));
    QVERIFY(!boxA.intersects(boxC));
    QVERIFY(boxA.equals(boxA));

    // null 操作数一律 false
    QVERIFY(!boxA.intersects(core::Geometry()));
    QVERIFY(!core::Geometry().intersects(boxA));

    // 点距：点 (0,0) 到 (3,4) = 5
    const core::Geometry p0 = core::Geometry::fromWkt(QStringLiteral("POINT (0 0)"));
    const core::Geometry p1 = core::Geometry::fromWkt(QStringLiteral("POINT (3 4)"));
    QCOMPARE(p0.distance(p1), 5.0);
}

void TestGeometry::operations()
{
    const core::Geometry boxA =
        core::Geometry::fromWkt(QStringLiteral("POLYGON ((0 0, 10 0, 10 10, 0 10, 0 0))"));
    const core::Geometry boxB =
        core::Geometry::fromWkt(QStringLiteral("POLYGON ((5 5, 15 5, 15 15, 5 15, 5 5))"));

    // 交集：两个 10×10 方块重叠 5×5
    const core::Geometry inter = boxA.intersection(boxB);
    QVERIFY(!inter.isNull());
    QCOMPARE(inter.area(), 25.0);

    // 不相交时交集为空
    const core::Geometry boxC =
        core::Geometry::fromWkt(QStringLiteral("POLYGON ((20 20, 25 20, 25 25, 20 25, 20 20))"));
    QVERIFY(boxA.intersection(boxC).isEmpty());

    // buffer：点缓冲 2（默认 8 段近似圆），面积接近 4π
    const core::Geometry p = core::Geometry::fromWkt(QStringLiteral("POINT (0 0)"));
    const double bufferedArea = p.buffer(2.0).area();
    QVERIFY(qAbs(bufferedArea - 4.0 * 3.14159265358979) < 0.5);

    // centroid：正方形中心 (5,5)
    const core::Geometry c = boxA.centroid();
    QVERIFY(!c.isNull());
    QCOMPARE(c.wkbType(), core::WkbType::Point);
    QCOMPARE(c.asWkt(), QStringLiteral("POINT (5 5)"));
}

void TestGeometry::measures()
{
    const core::Geometry square =
        core::Geometry::fromWkt(QStringLiteral("POLYGON ((0 0, 10 0, 10 10, 0 10, 0 0))"));
    QCOMPARE(square.area(), 100.0);
    QCOMPARE(square.length(), 40.0);

    const core::Geometry line =
        core::Geometry::fromWkt(QStringLiteral("LINESTRING (0 0, 3 4)"));
    QCOMPARE(line.length(), 5.0);
    QCOMPARE(line.area(), 0.0);

    QVERIFY(qIsNaN(core::Geometry().area()));
    QVERIFY(qIsNaN(core::Geometry().length()));
}

void TestGeometry::copyIndependence()
{
    const core::Geometry g1 =
        core::Geometry::fromWkt(QStringLiteral("POLYGON ((0 0, 10 0, 10 10, 0 10, 0 0))"));
    core::Geometry g2 = g1;                 // 深拷贝

    core::Geometry replaced = g1;
    replaced = core::Geometry::fromWkt(QStringLiteral("POINT (1 1)"));   // 销毁 g1 的底层几何

    // g2 必须不受 g1 赋值/销毁影响（浅拷贝会悬空或崩溃）
    QCOMPARE(g2.asWkt(),
             QStringLiteral("POLYGON ((0 0, 10 0, 10 10, 0 10, 0 0))"));
    QCOMPARE(g2.area(), 100.0);
}

void TestGeometry::moveSemantics()
{
    core::Geometry g1 =
        core::Geometry::fromWkt(QStringLiteral("POINT (7 7)"));
    const core::Geometry g2 = std::move(g1);
    QVERIFY(g1.isNull());                   // 源被掏空
    QCOMPARE(g2.asWkt(), QStringLiteral("POINT (7 7)"));
}

void TestGeometry::valueEquality()
{
    QVERIFY(core::Geometry() == core::Geometry());          // null == null
    const core::Geometry p = core::Geometry::fromWkt(QStringLiteral("POINT (1 1)"));
    QVERIFY(core::Geometry() != p);                         // null != 几何
    QVERIFY(p == core::Geometry::fromWkt(QStringLiteral("POINT (1 1)")));
    QVERIFY(p != core::Geometry::fromWkt(QStringLiteral("POINT (2 2)")));
}

void TestGeometry::boundingBox()
{
    const core::Geometry g =
        core::Geometry::fromWkt(QStringLiteral("POLYGON ((0 0, 10 0, 10 10, 0 10, 0 0))"));
    QCOMPARE(g.boundingBox(), QRectF(0.0, 0.0, 10.0, 10.0));
    QVERIFY(core::Geometry().boundingBox().isNull());
}

void TestGeometry::wkbTypeDetection()
{
    const auto typeOf = [](const char *wkt) {
        return core::Geometry::fromWkt(QString::fromLatin1(wkt)).wkbType();
    };
    QCOMPARE(typeOf("POINT (1 1)"), core::WkbType::Point);
    QCOMPARE(typeOf("LINESTRING (0 0, 1 1)"), core::WkbType::LineString);
    QCOMPARE(typeOf("POLYGON ((0 0, 1 0, 1 1, 0 0))"), core::WkbType::Polygon);
    QCOMPARE(typeOf("MULTIPOINT ((1 1), (2 2))"), core::WkbType::MultiPoint);
    QCOMPARE(typeOf("MULTILINESTRING ((0 0, 1 1), (2 2, 3 3))"), core::WkbType::MultiLineString);
    QCOMPARE(typeOf("MULTIPOLYGON (((0 0, 1 0, 1 1, 0 0)))"), core::WkbType::MultiPolygon);
    QCOMPARE(typeOf("GEOMETRYCOLLECTION (POINT (1 1), LINESTRING (0 0, 1 1))"),
             core::WkbType::GeometryCollection);
    QCOMPARE(core::Geometry().wkbType(), core::WkbType::Unknown);
}

QTEST_GUILESS_MAIN(TestGeometry)
#include "tst_geometry.moc"
