// ============================================================================
// tst_navformat.cpp —— 标准化导航数据格式测试
// 所属：tests（经 ctest 运行，链接 osm_core）
//
// 覆盖：OSM→导航规范化、名称/方向/限速/地址规则、确定性字节输出、
//       .osmnav 全量往返、ID 索引随机读取、名称倒排索引、空数据、坏 magic、
//       坏版本、截断文件和取消/进度契约。
// ============================================================================

#include "io/format/navdata.h"
#include "io/format/navformat.h"
#include "io/format/navreader.h"
#include "io/format/navwriter.h"

#include <QBuffer>
#include <QFile>
#include <QtTest>

using namespace osm::nav;

namespace {

osm::OsmData makeOsmSample()
{
    osm::OsmData data;
    data.sourceFile = QStringLiteral("nav-sample.osm");
    data.bounds = osm::Bounds{true, 30.0, 114.0, 30.1, 114.1};

    auto addNode = [&data](qint64 id, double lat, double lon,
                           QVector<osm::Tag> tags = {}) {
        osm::Node node;
        node.id = id;
        node.lat = lat;
        node.lon = lon;
        node.tags = std::move(tags);
        data.addNode(node);
    };
    addNode(1, 30.01, 114.01);
    addNode(2, 30.02, 114.02);
    addNode(3, 30.03, 114.03);
    addNode(10, 30.04, 114.04,
            {{QStringLiteral("amenity"), QStringLiteral("cafe")},
             {QStringLiteral("name"), QStringLiteral(" 测试  咖啡 ")},
             {QStringLiteral("addr:city"), QStringLiteral("武汉")},
             {QStringLiteral("addr:street"), QStringLiteral("测试路")},
             {QStringLiteral("addr:housenumber"), QStringLiteral("10号")}});
    addNode(11, 30.05, 114.05,
            {{QStringLiteral("shop"), QStringLiteral("bakery")}});
    addNode(12, 30.06, 114.06,
            {{QStringLiteral("highway"), QStringLiteral("traffic_signals")}});
    addNode(13, 30.07, 114.07,
            {{QStringLiteral("public_transport"), QStringLiteral("platform")},
             {QStringLiteral("name"), QStringLiteral("站台")}});

    osm::Way road;
    road.id = 100;
    road.nodeIds = {1, 2, 3};
    road.tags = {{QStringLiteral("highway"), QStringLiteral("primary")},
                 {QStringLiteral("name"), QStringLiteral("  Test   Road ")},
                 {QStringLiteral("ref"), QStringLiteral("G100")},
                 {QStringLiteral("oneway"), QStringLiteral("yes")},
                 {QStringLiteral("maxspeed"), QStringLiteral("30 mph")},
                 {QStringLiteral("bridge"), QStringLiteral("yes")}};
    road.timestampMs = 1700000000123;
    data.addWay(road);

    osm::Way roundabout;
    roundabout.id = 101;
    roundabout.nodeIds = {3, 2, 1};
    roundabout.tags = {{QStringLiteral("highway"), QStringLiteral("residential")},
                       {QStringLiteral("name"), QStringLiteral("环岛")},
                       {QStringLiteral("junction"), QStringLiteral("roundabout")},
                       {QStringLiteral("maxspeed"), QStringLiteral("50")}};
    data.addWay(roundabout);

    osm::Way missing;
    missing.id = 200;
    missing.nodeIds = {1, 99, 3};
    missing.tags = {{QStringLiteral("highway"), QStringLiteral("service")}};
    data.addWay(missing);

    osm::Way area;
    area.id = 201;
    area.nodeIds = {1, 2, 3, 1};
    area.tags = {{QStringLiteral("highway"), QStringLiteral("pedestrian")},
                 {QStringLiteral("area"), QStringLiteral("yes")}};
    data.addWay(area);

    osm::Way building;
    building.id = 202;
    building.nodeIds = {1, 2, 3, 1};
    building.tags = {{QStringLiteral("building"), QStringLiteral("yes")}};
    data.addWay(building);
    return data;
}

QByteArray writeSample(const NavDataset &data, QString *error = nullptr)
{
    QByteArray bytes;
    QBuffer buffer(&bytes);
    if (!buffer.open(QIODevice::WriteOnly))
        return {};
    QString localError;
    if (!NavWriter().write(buffer, data, &localError)) {
        if (error)
            *error = localError;
        return {};
    }
    return bytes;
}

} // namespace

class TstNavFormat : public QObject
{
    Q_OBJECT
private slots:
    void readExportedNavigation();
    void buildsNormalizedDataset();
    void writerIsDeterministic();
    void binaryRoundtripAndIndexes();
    void emptyRoundtrip();
    void rejectsBadMagic();
    void rejectsBadVersion();
    void rejectsTruncatedFile();
    void progressAndCancelContract();
};

void TstNavFormat::buildsNormalizedDataset()
{
    NavDataset dataset;
    NavBuildReport report;
    NavBuildOptions options;
    options.createdAtMs = 1700000000000;
    QString error;
    QVERIFY2(buildNavDataset(makeOsmSample(), dataset, &report, &error, options),
             qPrintable(error));

    QCOMPARE(dataset.roads.size(), 2);
    QCOMPARE(dataset.pois.size(), 3);
    QCOMPARE(report.emittedRoads, qint64(2));
    QCOMPARE(report.emittedPois, qint64(3));
    QCOMPARE(report.skippedRoadArea, qint64(1));
    QCOMPARE(report.skippedRoadMissingNode, qint64(1));
    QCOMPARE(report.skippedRoadWithoutHighway, qint64(1));
    QCOMPARE(dataset.info.createdAtMs, qint64(1700000000000));
    QCOMPARE(dataset.info.sourceFile, QStringLiteral("nav-sample.osm"));
    QCOMPARE(dataset.info.crsEpsg, quint32(4326));

    const NavRoad &road = dataset.roads.first();
    QCOMPARE(road.sourceWayId, qint64(100));
    QCOMPARE(road.name, QStringLiteral("Test   Road"));
    QCOMPARE(road.ref, QStringLiteral("G100"));
    QCOMPARE(road.highway, QStringLiteral("primary"));
    QCOMPARE(int(road.roadClass), int(NavRoadClass::Primary));
    QCOMPARE(int(road.direction), int(NavRoadDirection::Forward));
    QCOMPARE(road.speedLimitKph, quint16(48));
    QVERIFY((road.flags & kRoadFlagBridge) != 0);
    QCOMPARE(road.startNodeId(), qint64(1));
    QCOMPARE(road.endNodeId(), qint64(3));
    QCOMPARE(road.points.size(), 3);

    const NavRoad &roundabout = dataset.roads.at(1);
    QCOMPARE(int(roundabout.direction), int(NavRoadDirection::Forward));
    QVERIFY((roundabout.flags & kRoadFlagRoundabout) != 0);
    QCOMPARE(roundabout.speedLimitKph, quint16(50));

    QHash<qint64, const NavPoi *> pois;
    for (const NavPoi &poi : dataset.pois)
        pois.insert(poi.sourceNodeId, &poi);
    QVERIFY(pois.contains(10));
    QVERIFY(pois.contains(11));
    QVERIFY(pois.contains(13));
    QVERIFY(!pois.contains(12));
    QCOMPARE(pois.value(10)->name, QStringLiteral("测试  咖啡"));
    QCOMPARE(int(pois.value(10)->category), int(NavPoiCategory::Amenity));
    QCOMPARE(pois.value(10)->categoryValue, QStringLiteral("cafe"));
    QCOMPARE(pois.value(10)->address, QStringLiteral("武汉, 测试路, 10号"));
    QCOMPARE(int(pois.value(13)->category), int(NavPoiCategory::PublicTransport));
    QCOMPARE(normalizeNavName(QStringLiteral("  Test   Road ")), QStringLiteral("test road"));
}

void TstNavFormat::writerIsDeterministic()
{
    NavDataset dataset;
    NavBuildOptions options;
    options.createdAtMs = 1700000000000;
    QString error;
    QVERIFY2(buildNavDataset(makeOsmSample(), dataset, nullptr, &error, options),
             qPrintable(error));
    const QByteArray first = writeSample(dataset, &error);
    QVERIFY2(!first.isEmpty(), qPrintable(error));
    const QByteArray second = writeSample(dataset, &error);
    QVERIFY2(!second.isEmpty(), qPrintable(error));
    QCOMPARE(first, second);
    QCOMPARE(first.left(8), QByteArray(kFileMagic, 8));
}

void TstNavFormat::binaryRoundtripAndIndexes()
{
    NavDataset source;
    NavBuildOptions options;
    options.createdAtMs = 1700000000000;
    QString error;
    QVERIFY2(buildNavDataset(makeOsmSample(), source, nullptr, &error, options),
             qPrintable(error));
    const QByteArray bytes = writeSample(source, &error);
    QVERIFY2(!bytes.isEmpty(), qPrintable(error));

    QBuffer buffer;
    buffer.setData(bytes);
    QVERIFY(buffer.open(QIODevice::ReadOnly));
    NavReader reader;
    NavFileInfo info;
    QVERIFY2(reader.readFileInfo(buffer, info, &error), qPrintable(error));
    QCOMPARE(info.version, quint16(1));
    QCOMPARE(info.roadCount, quint64(2));
    QCOMPARE(info.poiCount, quint64(3));
    QVERIFY(info.bounds.valid);
    QCOMPARE(info.sourceFile, QStringLiteral("nav-sample.osm"));

    NavIndex index;
    QVERIFY2(reader.readIndex(buffer, info, index, &error), qPrintable(error));
    QCOMPARE(index.ids.size(), 5);
    QVERIFY(index.findRoad(100));
    QVERIFY(index.findPoi(10));
    QVERIFY(!index.findRoad(999));
    const QVector<NavNameRef> refs = index.refsForName(QStringLiteral("TEST ROAD"));
    QCOMPARE(refs.size(), 1);
    QCOMPARE(refs.first().kind, NavElementKind::Road);
    QCOMPARE(refs.first().sourceId, qint64(100));
    QCOMPARE(index.refsForName(QStringLiteral("G100")).size(), 1);

    NavRoad road;
    QVERIFY2(reader.readRoadById(buffer, info, index, 100, road, &error), qPrintable(error));
    QCOMPARE(road.points.size(), 3);
    QCOMPARE(road.points.first().nodeId, qint64(1));
    QCOMPARE(road.points.last().nodeId, qint64(3));

    NavPoi poi;
    QVERIFY2(reader.readPoiById(buffer, info, index, 10, poi, &error), qPrintable(error));
    QCOMPARE(poi.name, QStringLiteral("测试  咖啡"));
    QCOMPARE(poi.address, QStringLiteral("武汉, 测试路, 10号"));

    NavDataset decoded;
    NavIndex decodedIndex;
    QVERIFY2(reader.read(buffer, decoded, &decodedIndex, &error), qPrintable(error));
    QCOMPARE(decoded.roads.size(), source.roads.size());
    QCOMPARE(decoded.pois.size(), source.pois.size());
    QCOMPARE(decoded.roads.first().sourceWayId, source.roads.first().sourceWayId);
    QCOMPARE(decoded.roads.first().direction, source.roads.first().direction);
    QCOMPARE(decoded.roads.first().speedLimitKph, source.roads.first().speedLimitKph);
    QCOMPARE(decoded.pois.first().category, source.pois.first().category);
    QCOMPARE(decodedIndex.ids.size(), index.ids.size());
    QCOMPARE(decodedIndex.names.size(), index.names.size());
}

void TstNavFormat::emptyRoundtrip()
{
    NavDataset empty;
    empty.info.createdAtMs = 1700000000000;
    empty.info.sourceFile = QStringLiteral("empty.osm");
    const QByteArray bytes = writeSample(empty);
    QVERIFY(!bytes.isEmpty());

    QBuffer buffer;
    buffer.setData(bytes);
    QVERIFY(buffer.open(QIODevice::ReadOnly));
    NavDataset decoded;
    QString error;
    QVERIFY2(NavReader().read(buffer, decoded, nullptr, &error), qPrintable(error));
    QVERIFY(decoded.roads.isEmpty());
    QVERIFY(decoded.pois.isEmpty());
    QCOMPARE(decoded.info.sourceFile, QStringLiteral("empty.osm"));
}

void TstNavFormat::rejectsBadMagic()
{
    NavDataset dataset;
    QString error;
    QVERIFY2(buildNavDataset(makeOsmSample(), dataset, nullptr, &error), qPrintable(error));
    QByteArray bytes = writeSample(dataset, &error);
    QVERIFY(!bytes.isEmpty());
    bytes[0] = 'X';
    QBuffer buffer;
    buffer.setData(bytes);
    QVERIFY(buffer.open(QIODevice::ReadOnly));
    NavFileInfo info;
    QVERIFY(!NavReader().readFileInfo(buffer, info, &error));
    QVERIFY(error.contains(QStringLiteral("magic")));
}

void TstNavFormat::rejectsBadVersion()
{
    NavDataset dataset;
    QString error;
    QVERIFY2(buildNavDataset(makeOsmSample(), dataset, nullptr, &error), qPrintable(error));
    QByteArray bytes = writeSample(dataset, &error);
    QVERIFY(!bytes.isEmpty());
    bytes[8] = char(2);
    QBuffer buffer;
    buffer.setData(bytes);
    QVERIFY(buffer.open(QIODevice::ReadOnly));
    NavFileInfo info;
    QVERIFY(!NavReader().readFileInfo(buffer, info, &error));
    QVERIFY(error.contains(QStringLiteral("版本")));
}

void TstNavFormat::rejectsTruncatedFile()
{
    NavDataset dataset;
    QString error;
    QVERIFY2(buildNavDataset(makeOsmSample(), dataset, nullptr, &error), qPrintable(error));
    QByteArray bytes = writeSample(dataset, &error);
    QVERIFY(bytes.size() > 300);
    bytes.chop(20);
    QBuffer buffer;
    buffer.setData(bytes);
    QVERIFY(buffer.open(QIODevice::ReadOnly));
    NavFileInfo info;
    QVERIFY(!NavReader().readFileInfo(buffer, info, &error));
    QVERIFY(error.contains(QStringLiteral("长度")));
}

void TstNavFormat::progressAndCancelContract()
{
    NavDataset dataset;
    QString error;
    QVERIFY2(buildNavDataset(makeOsmSample(), dataset, nullptr, &error), qPrintable(error));

    QByteArray bytes;
    QBuffer writeBuffer(&bytes);
    QVERIFY(writeBuffer.open(QIODevice::WriteOnly));
    QVector<double> writeProgress;
    QVERIFY2(NavWriter().write(writeBuffer, dataset, &error,
                              [&writeProgress](double p) { writeProgress.append(p); }),
             qPrintable(error));
    QVERIFY(!writeProgress.isEmpty());
    QCOMPARE(writeProgress.last(), 1.0);

    QBuffer readBuffer;
    readBuffer.setData(bytes);
    QVERIFY(readBuffer.open(QIODevice::ReadOnly));
    QVector<double> readProgress;
    NavDataset decoded;
    QVERIFY2(NavReader().read(readBuffer, decoded, nullptr, &error,
                              [&readProgress](double p) { readProgress.append(p); }),
             qPrintable(error));
    QVERIFY(!readProgress.isEmpty());
    QCOMPARE(readProgress.last(), 1.0);

    QBuffer cancelledOutput;
    QVERIFY(cancelledOutput.open(QIODevice::WriteOnly));
    std::atomic_bool cancel{true};
    QVERIFY(!NavWriter().write(cancelledOutput, dataset, &error, {}, &cancel));
    QVERIFY(error.contains(QStringLiteral("取消")));
}

void TstNavFormat::readExportedNavigation()
{
    const QString path=qEnvironmentVariable("G1_NAV_FILE");
    if (path.isEmpty()) QSKIP("optional exported file");
    QFile file(path);
    QVERIFY(file.open(QIODevice::ReadOnly));
    NavReader reader; NavDataset data; NavIndex index; QString error;
    QVERIFY2(reader.read(file,data,&index,&error),qPrintable(error));
    QVERIFY(!data.roads.isEmpty()); QVERIFY(!data.pois.isEmpty());
    QVERIFY(index.findRoad(data.roads.first().sourceWayId));
    bool found=false;
    for(const auto &poi:data.pois) {
        if(poi.name.isEmpty()) continue;
        for(const auto &ref:index.refsForName(poi.name))
            if(ref.sourceId==poi.sourceNodeId && ref.kind==NavElementKind::Poi) found=true;
        if(found) break;
    }
    QVERIFY(found);
    qInfo()<<"roads"<<data.roads.size()<<"POI"<<data.pois.size();
}
QTEST_APPLESS_MAIN(TstNavFormat)
#include "tst_navformat.moc"
