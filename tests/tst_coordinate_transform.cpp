// ============================================================================
// tst_coordinate_transform.cpp —— core::CoordinateTransform 单元测试
// 覆盖：GCJ02 已知点/境外原值/往返/矩形边界、BD09 往返与组合、Web 墨卡托
//       已知值/纬度截断/往返、距离工具。
// 参考值来源：公开 GCJ02 解析式的独立 Python 实现（build 目录下的
//       coord_ref.py，不入库），并在 docs/reports/coord-transform-validation.md
//       里与 coordTransform_py 的官方测试向量、pyproj 3.7.2 做交叉验证。
// ============================================================================

#include "data/geometry/CoordinateTransform.h"
#include "data/geometry/CrsCatalog.h"

#include <QtTest>

#include <cmath>

namespace {

constexpr double kDegreeTolerance = 1e-6;   // 约 0.1 m
constexpr double kMeterTolerance = 1e-3;

bool near(double actual, double expected, double tolerance)
{
    return std::abs(actual - expected) <= tolerance;
}

// 中国范围内的一组代表点（WGS84）
struct Sample {
    const char *name;
    core::LonLat point;
    core::LonLat gcj02;   // 独立实现算出的参考值
};

const Sample kSamples[] = {
    { "天安门", { 116.3912757, 39.9062170 }, { 116.3975167053, 39.9076182085 } },
    { "上海人民广场", { 121.4737010, 31.2304160 }, { 121.4782240574, 31.2284737422 } },
    { "广州塔", { 113.3245530, 23.1064140 }, { 113.3299743133, 23.1038122305 } },
    { "武汉黄鹤楼", { 114.3025110, 30.5448890 }, { 114.3079477149, 30.5424570929 } },
};

} // namespace

class TestCoordinateTransform : public QObject
{
    Q_OBJECT

private slots:
    void gcj02KnownPoints();
    void outsideChinaIdentity();
    void gcj02RoundTrip();
    void gcj02BoundaryRoundTrip();
    void bd09RoundTrip();
    void datumComposition();
    void webMercatorKnownValues();
    void webMercatorClamp();
    void webMercatorRoundTrip();
    void distanceMeters();
    void crsCatalogProjectionsMatchProj();
    void crsCatalogRoundTrip();
};

void TestCoordinateTransform::gcj02KnownPoints()
{
    for (const Sample &sample : kSamples) {
        const core::LonLat gcj = core::CoordinateTransform::wgs84ToGcj02(sample.point);
        QVERIFY2(near(gcj.lon, sample.gcj02.lon, kDegreeTolerance),
                 qPrintable(QStringLiteral("%1 的 GCJ02 经度偏差过大")
                                .arg(QString::fromUtf8(sample.name))));
        QVERIFY2(near(gcj.lat, sample.gcj02.lat, kDegreeTolerance),
                 qPrintable(QStringLiteral("%1 的 GCJ02 纬度偏差过大")
                                .arg(QString::fromUtf8(sample.name))));

        // 中国大陆的 GCJ02 偏移量在几百米量级；若公式漏项会明显偏离
        const double offset =
            core::CoordinateTransform::distanceMeters(sample.point, gcj);
        QVERIFY2(offset > 200.0 && offset < 800.0,
                 qPrintable(QStringLiteral("%1 的偏移量 %2 m 超出预期")
                                .arg(QString::fromUtf8(sample.name))
                                .arg(offset)));
    }
}

void TestCoordinateTransform::outsideChinaIdentity()
{
    const core::LonLat points[] = {
        { 0.0, 0.0 },        // 几内亚湾
        { 139.7, 35.7 },     // 东京
        { -74.0, 40.7 },     // 纽约
        { 72.0, 20.0 },      // 矩形西界之外
        { 130.0, 60.0 },     // 矩形北界之外
    };
    for (const core::LonLat &point : points) {
        QVERIFY(!core::CoordinateTransform::isInChina(point));
        const core::LonLat gcj = core::CoordinateTransform::wgs84ToGcj02(point);
        QCOMPARE(gcj.lon, point.lon);
        QCOMPARE(gcj.lat, point.lat);
        QCOMPARE(core::CoordinateTransform::gcj02ToWgs84(point).lon, point.lon);
        QCOMPARE(core::CoordinateTransform::gcj02ToWgs84(point).lat, point.lat);
    }

    QVERIFY(core::CoordinateTransform::isInChina({ 116.3912757, 39.9062170 }));
}

void TestCoordinateTransform::gcj02RoundTrip()
{
    int checked = 0;
    double maxError = 0.0;
    for (double lon = 74.0; lon <= 134.0 + 1e-9; lon += 0.5) {
        for (double lat = 18.0; lat <= 53.0 + 1e-9; lat += 0.5) {
            const core::LonLat wgs{ lon, lat };
            const core::LonLat gcj = core::CoordinateTransform::wgs84ToGcj02(wgs);
            const core::LonLat back = core::CoordinateTransform::gcj02ToWgs84(gcj);
            const double error = std::max(std::abs(back.lon - wgs.lon),
                                          std::abs(back.lat - wgs.lat));
            maxError = std::max(maxError, error);
            ++checked;
        }
    }
    QVERIFY(checked > 7000);
    QVERIFY2(maxError < 1e-7,
             qPrintable(QStringLiteral("最大往返误差 %1° 超过 1e-7°").arg(maxError)));
}

void TestCoordinateTransform::gcj02BoundaryRoundTrip()
{
    // 矩形四边（故意贴边）：正算可能把点推出矩形，反解必须仍能还原。
    // 西边界曾因迭代振荡出现 570 m 误差；东/北边界曾因境外原值返回出现
    // 200–500 m 误差。
    const core::LonLat edgePoints[] = {
        { 72.004, 26.8 },     // 西界
        { 137.8347, 40.0 },   // 东界
        { 100.0, 0.8293 },    // 南界
        { 100.0, 55.8271 },   // 北界
        { 72.0041, 0.83 },    // 西南角内侧
        { 137.8346, 55.827 }, // 东北角内侧
    };

    double maxError = 0.0;
    for (const core::LonLat &wgs : edgePoints) {
        const core::LonLat gcj = core::CoordinateTransform::wgs84ToGcj02(wgs);
        const core::LonLat back = core::CoordinateTransform::gcj02ToWgs84(gcj);
        const double error = std::max(std::abs(back.lon - wgs.lon),
                                      std::abs(back.lat - wgs.lat));
        maxError = std::max(maxError, error);
    }
    QVERIFY2(maxError < 1e-7,
             qPrintable(QStringLiteral("边界点最大往返误差 %1° 超过 1e-7°").arg(maxError)));

    // 远离矩形的境外点仍必须原值返回，不能被偏移量拉进来。
    const core::LonLat abroad{ 139.7, 35.7 };
    QCOMPARE(core::CoordinateTransform::gcj02ToWgs84(abroad).lon, abroad.lon);
    QCOMPARE(core::CoordinateTransform::gcj02ToWgs84(abroad).lat, abroad.lat);
}

void TestCoordinateTransform::bd09RoundTrip()
{
    double maxMeters = 0.0;
    for (const Sample &sample : kSamples) {
        const core::LonLat gcj = core::CoordinateTransform::wgs84ToGcj02(sample.point);
        const core::LonLat bd = core::CoordinateTransform::gcj02ToBd09(gcj);
        const core::LonLat back = core::CoordinateTransform::bd09ToGcj02(bd);
        maxMeters = std::max(maxMeters,
                             core::CoordinateTransform::distanceMeters(gcj, back));
    }
    // 官方逆变换是近似式（不是严格逆），公开实现的往返残差在分米以内；
    // 实测广州约 0.12 m，仍远小于作业要求的 1 m。
    QVERIFY2(maxMeters < 0.2,
             qPrintable(QStringLiteral("BD09 往返最大残差 %1 m 超过 0.2 m").arg(maxMeters)));
}

void TestCoordinateTransform::datumComposition()
{
    for (const Sample &sample : kSamples) {
        const core::LonLat direct = core::CoordinateTransform::convert(
            sample.point, core::GeoDatum::Wgs84, core::GeoDatum::Bd09);
        const core::LonLat staged = core::CoordinateTransform::gcj02ToBd09(
            core::CoordinateTransform::wgs84ToGcj02(sample.point));
        QVERIFY(near(direct.lon, staged.lon, 1e-12));
        QVERIFY(near(direct.lat, staged.lat, 1e-12));

        // 同基准面原值返回
        const core::LonLat same = core::CoordinateTransform::convert(
            sample.point, core::GeoDatum::Gcj02, core::GeoDatum::Gcj02);
        QCOMPARE(same.lon, sample.point.lon);
        QCOMPARE(same.lat, sample.point.lat);
    }

    QCOMPARE(core::CoordinateTransform::datumName(core::GeoDatum::Wgs84),
             QStringLiteral("WGS84"));
    QCOMPARE(core::CoordinateTransform::datumName(core::GeoDatum::Gcj02),
             QStringLiteral("GCJ02"));
    QCOMPARE(core::CoordinateTransform::datumName(core::GeoDatum::Bd09),
             QStringLiteral("BD09"));
}

void TestCoordinateTransform::webMercatorKnownValues()
{
    const core::WebMercatorPoint origin =
        core::CoordinateTransform::toWebMercator({ 0.0, 0.0 });
    QVERIFY(near(origin.x, 0.0, 1e-9));
    QVERIFY(near(origin.y, 0.0, 1e-9));

    // 赤道上经度 180° 对应半个赤道周长
    const core::WebMercatorPoint east =
        core::CoordinateTransform::toWebMercator({ 180.0, 0.0 });
    QVERIFY(near(east.x, 20037508.342789244, 1e-6));
    QVERIFY(near(east.y, 0.0, 1e-6));

    // 极限纬度对应 |y| ≈ 20037508.343 m（见头文件里的取值说明）
    const core::WebMercatorPoint north = core::CoordinateTransform::toWebMercator(
        { 0.0, core::CoordinateTransform::WebMercatorMaxLatitude });
    QVERIFY(near(north.x, 0.0, 1e-9));
    QVERIFY(near(north.y, 20037508.343038812, 1e-4));

    // 与 pyproj 3.7.2 对天安门的 EPSG:3857 结果一致（见验证报告）
    const core::WebMercatorPoint beijing = core::CoordinateTransform::toWebMercator(
        { 116.3912757, 39.9062170 });
    QVERIFY(near(beijing.x, 12956617.543703517, 1e-6));
    QVERIFY(near(beijing.y, 4852323.333826006, 1e-6));
}

void TestCoordinateTransform::webMercatorClamp()
{
    bool clamped = false;
    const core::WebMercatorPoint north = core::CoordinateTransform::toWebMercator(
        { 10.0, 89.0 }, &clamped);
    QVERIFY(clamped);
    QVERIFY(near(north.y, 20037508.343038812, 1e-4));

    clamped = true;
    const core::WebMercatorPoint south = core::CoordinateTransform::toWebMercator(
        { 10.0, -89.0 }, &clamped);
    QVERIFY(clamped);
    QVERIFY(near(south.y, -20037508.343038812, 1e-4));

    // 未超限时不得误报截断
    clamped = true;
    core::CoordinateTransform::toWebMercator({ 10.0, 45.0 }, &clamped);
    QVERIFY(!clamped);

    const core::LonLat back =
        core::CoordinateTransform::fromWebMercator(north);
    QVERIFY(near(back.lat, core::CoordinateTransform::WebMercatorMaxLatitude, 1e-9));
    QVERIFY(near(back.lon, 10.0, 1e-12));
}

void TestCoordinateTransform::webMercatorRoundTrip()
{
    double maxError = 0.0;
    for (double lon = -180.0; lon <= 180.0 + 1e-9; lon += 5.0) {
        for (double lat = -85.0; lat <= 85.0 + 1e-9; lat += 5.0) {
            const core::LonLat source{ lon, lat };
            const core::WebMercatorPoint projected =
                core::CoordinateTransform::toWebMercator(source);
            const core::LonLat back =
                core::CoordinateTransform::fromWebMercator(projected);
            maxError = std::max(maxError,
                                std::max(std::abs(back.lon - source.lon),
                                         std::abs(back.lat - source.lat)));
        }
    }
    QVERIFY2(maxError < 1e-9,
             qPrintable(QStringLiteral("最大投影往返误差 %1° 超过 1e-9°").arg(maxError)));
}

void TestCoordinateTransform::distanceMeters()
{
    const double oneDegree = core::CoordinateTransform::distanceMeters(
        { 116.0, 39.0 }, { 116.0, 40.0 });
    QVERIFY(oneDegree > 111000.0 && oneDegree < 111400.0);

    QCOMPARE(core::CoordinateTransform::distanceMeters({ 1.0, 2.0 }, { 1.0, 2.0 }),
             0.0);
}


// 与 pyproj 3.7.2 的参考值对照（见验证报告）：UTM、CGCS2000 高斯-克吕格、
// World Mercator。容差 1 mm——级数截断在毫米级，超过就说明公式或参数写错。
void TestCoordinateTransform::crsCatalogProjectionsMatchProj()
{
    struct Case { const char *authId; core::LonLat point; double x; double y; };
    const Case cases[] = {
        { "EPSG:32650", { 114.0, 30.0 }, 210590.346764, 3322575.904385 },
        { "EPSG:32650", { 116.3912757, 39.9062170 }, 447968.286861, 4417525.630082 },
        { "EPSG:32750", { 114.0, 30.0 }, 210590.346764, 13322575.904385 },
        { "EPSG:4547", { 114.0, 30.0 }, 500000.0, 3320113.397845 },
        { "EPSG:4547", { 116.3912757, 39.9062170 }, 704489.960769, 4421854.412605 },
        { "EPSG:3395", { 114.0, 30.0 }, 12690421.950433, 3482189.085409 },
        { "EPSG:3857", { 116.3912757, 39.9062170 }, 12956617.543704, 4852323.333826 },
    };
    for (const auto &c : cases) {
        const core::CrsSpec *crs = core::findCrs(QString::fromLatin1(c.authId));
        QVERIFY2(crs, c.authId);
        core::CrsPoint out;
        QVERIFY(core::toCrs(*crs, c.point, &out));
        QVERIFY2(std::abs(out.x - c.x) < 1e-3,
                 qPrintable(QStringLiteral("%1 x: %2 vs %3")
                                .arg(QString::fromLatin1(c.authId))
                                .arg(out.x, 0, 'f', 6).arg(c.x, 0, 'f', 6)));
        QVERIFY2(std::abs(out.y - c.y) < 1e-3,
                 qPrintable(QStringLiteral("%1 y: %2 vs %3")
                                .arg(QString::fromLatin1(c.authId))
                                .arg(out.y, 0, 'f', 6).arg(c.y, 0, 'f', 6)));
    }
    // 地理坐标系：CGCS2000 与 WGS84 按同一坐标处理
    const core::CrsSpec *cgcs = core::findCrs(QStringLiteral("EPSG:4490"));
    QVERIFY(cgcs);
    core::CrsPoint geo;
    QVERIFY(core::toCrs(*cgcs, { 114.25, 30.5 }, &geo));
    QVERIFY(near(geo.x, 114.25, 1e-9));
    QVERIFY(near(geo.y, 30.5, 1e-9));
}

void TestCoordinateTransform::crsCatalogRoundTrip()
{
    const char *ids[] = { "EPSG:32650", "EPSG:32750", "EPSG:4547", "EPSG:3395",
                          "EPSG:3857", "EPSG:4490" };
    for (const char *id : ids) {
        const core::CrsSpec *crs = core::findCrs(QString::fromLatin1(id));
        QVERIFY2(crs, id);
        for (double lon = 112.0; lon <= 118.0; lon += 1.0) {
            for (double lat = 28.0; lat <= 34.0; lat += 1.0) {
                core::CrsPoint projected;
                QVERIFY(core::toCrs(*crs, { lon, lat }, &projected));
                core::LonLat back;
                QVERIFY(core::fromCrs(*crs, projected, &back));
                QVERIFY2(std::abs(back.lon - lon) < 1e-9 && std::abs(back.lat - lat) < 1e-9,
                         qPrintable(QStringLiteral("%1 往返 (%2,%3) → (%4,%5)")
                                        .arg(QString::fromLatin1(id))
                                        .arg(lon).arg(lat)
                                        .arg(back.lon, 0, 'f', 9)
                                        .arg(back.lat, 0, 'f', 9)));
            }
        }
    }
}

QTEST_GUILESS_MAIN(TestCoordinateTransform)
#include "tst_coordinate_transform.moc"
