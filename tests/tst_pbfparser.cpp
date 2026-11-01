#include "io/parser/osmparser.h"
#include "data/osm/osmdata.h"
#include <QBuffer>
#include <QtTest>

namespace {
QByteArray number(quint64 v) {
    QByteArray result;
    do { const quint8 byte = v & 127; v >>= 7; result.append(char(byte | (v ? 128 : 0))); } while (v);
    return result;
}
quint64 zig(qint64 v) { return (quint64(v) << 1) ^ quint64(v >> 63); }
QByteArray integer(int field, quint64 v) { return number(quint64(field) << 3) + number(v); }
QByteArray bytes(int field, const QByteArray &value) { return number((quint64(field) << 3) | 2) + number(value.size()) + value; }
QByteArray packed(std::initializer_list<quint64> values) { QByteArray result; for (auto v : values) result += number(v); return result; }
QByteArray fixture(bool compressed, bool malformed = false, bool metadata = false, qint64 dateGranularity = 1000)
{
    QByteArray strings;
    for (const auto &s : QList<QByteArray>{"", "highway", "residential", "name", QByteArray::fromStdString("Test Road"), "amenity", "bench"}) strings += bytes(1, s);
    const auto dense = (metadata ? bytes(5, bytes(2, packed({zig(10000), zig(-100), zig(200)}))) : QByteArray{}) + bytes(1, packed({zig(100), zig(-5), zig(15)})) +
        bytes(8, malformed ? packed({zig(300000000)}) : packed({zig(300000000), zig(1), zig(-2)})) +
        bytes(9, packed({zig(1140000000), zig(1), zig(1)})) + bytes(10, packed({5, 6, 0, 0, 0}));
    const auto way = integer(1, 200) + (metadata ? bytes(4, integer(2, 20000)) : QByteArray{}) + bytes(2, packed({1, 3})) + bytes(3, packed({2, 4})) + bytes(8, packed({zig(100), zig(-5), zig(15)}));
    const auto relation = integer(1, 300) + (metadata ? bytes(4, integer(2, 30000)) : QByteArray{}) + bytes(8, packed({0})) + bytes(9, packed({zig(200)})) + bytes(10, packed({1}));
    // Global metadata follows the groups, exercising non-owning group views.
    const auto plain = integer(1, zig(500)) + bytes(4, integer(2, 40000)) + integer(8, zig(0)) + integer(9, zig(0));
    const auto block = bytes(1, strings) + bytes(2, bytes(2, dense) + bytes(3, way) + bytes(4, relation) + (metadata ? bytes(1, plain) : QByteArray{})) + integer(17, 100)
        + (dateGranularity == 1000 ? QByteArray{} : integer(18, dateGranularity));
    const auto blob = compressed ? integer(2, block.size()) + bytes(3, qCompress(block).mid(4)) : bytes(1, block);
    const auto header = bytes(1, "OSMData") + integer(3, blob.size());
    const auto size = quint32(header.size());
    QByteArray file; file.append(char(size >> 24)); file.append(char(size >> 16)); file.append(char(size >> 8)); file.append(char(size));
    return file + header + blob;
}
}
class TstPbfParser : public QObject {
    Q_OBJECT
private slots:
    void selectiveRetention() {
        auto file=fixture(true,true); // Malformed input must still fail even when filtering.
        QBuffer invalid(&file); invalid.open(QIODevice::ReadOnly);
        osm::OsmData data; QString error;
        data.retainElement=[](osm::RelationMember::Type type,qint64 id) {
            return type==osm::RelationMember::Type::Node && id==95;
        };
        auto parser=osm::OsmParser::createForPath("source.pbf");
        QVERIFY(!parser->parse(invalid,data,&error));
        file=fixture(true,false,true); QBuffer valid(&file); valid.open(QIODevice::ReadOnly);
        QVERIFY2(parser->parse(valid,data,&error),qPrintable(error));
        QCOMPARE(data.nodes.size(),1); QVERIFY(data.nodes.contains(95));
        QVERIFY(data.ways.isEmpty()); QVERIFY(data.relations.isEmpty());
    }
    void denseAndReferences_data() { QTest::addColumn<bool>("compressed"); QTest::newRow("raw") << false; QTest::newRow("zlib") << true; }
    void denseAndReferences() {
        QFETCH(bool, compressed);
        auto payload = fixture(compressed); QBuffer file(&payload); QVERIFY(file.open(QIODevice::ReadOnly));
        auto parser = osm::OsmParser::createForPath("test.osm.pbf"); QVERIFY(parser);
        osm::OsmData data; QString error;
        QVERIFY2(parser->parse(file, data, &error), qPrintable(error));
        QCOMPARE(data.nodes.size(), 3); QCOMPARE(data.ways.size(), 1); QCOMPARE(data.relations.size(), 1);
        QVERIFY(qAbs(data.nodes[95].lat - 30.0000001) < 1e-10);
        QVERIFY(qAbs(data.nodes[110].lon - 114.0000002) < 1e-10);
        QCOMPARE(data.nodes[100].tags[0].key, QString("amenity"));
        QCOMPARE(data.ways[200].nodeIds, (QVector<qint64>{100, 95, 110}));
        QCOMPARE(data.ways[200].tags[1].value, QString("Test Road"));
        QCOMPARE(data.relations[300].members[0].ref, qint64(200));
        QCOMPARE(data.relations[300].members[0].type, osm::RelationMember::Type::Way);
        data.summaryOnly = true; file.seek(0);
        QVERIFY(parser->parse(file, data, &error));
        QVERIFY(data.nodes.isEmpty()); QCOMPARE(data.summaryNodeCount, qint64(3));
        QCOMPARE(data.summaryTagKeyCounts["name"], qint64(1));
    }
    void timestamps_data() {
        QTest::addColumn<bool>("compressed"); QTest::addColumn<qint64>("granularity");
        QTest::newRow("default-raw") << false << qint64(1000);
        QTest::newRow("subsecond-zlib") << true << qint64(250);
    }
    void timestamps() {
        QFETCH(bool, compressed); QFETCH(qint64, granularity);
        auto payload = fixture(compressed, false, true, granularity);
        QBuffer file(&payload); file.open(QIODevice::ReadOnly);
        auto parser = osm::OsmParser::createForPath("test.pbf"); osm::OsmData data; QString error;
        QVERIFY2(parser->parse(file, data, &error), qPrintable(error));
        QCOMPARE(data.nodes[100].timestampMs, 10000 * granularity);
        QCOMPARE(data.nodes[95].timestampMs, 9900 * granularity);
        QCOMPARE(data.nodes[110].timestampMs, 10100 * granularity);
        QCOMPARE(data.nodes[500].timestampMs, 40000 * granularity);
        QCOMPARE(data.ways[200].timestampMs, 20000 * granularity);
        QCOMPARE(data.relations[300].timestampMs, 30000 * granularity);
        file.close(); payload = fixture(false, false, false); file.setData(payload); file.open(QIODevice::ReadOnly);
        QVERIFY(parser->parse(file, data, &error));
        QCOMPARE(data.nodes[100].timestampMs, osm::kUnknownTimestamp);
    }
    void invalidDenseAndCancellation() {
        auto payload = fixture(false, true); QBuffer file(&payload); file.open(QIODevice::ReadOnly);
        auto parser = osm::OsmParser::createForPath("test.pbf"); osm::OsmData data; QString error;
        QVERIFY(!parser->parse(file, data, &error)); QVERIFY(!error.isEmpty());
        std::atomic_bool cancel{true}; file.seek(0); QVERIFY(!parser->parse(file, data, &error, {}, &cancel));
        file.close(); payload = fixture(false, false, true, 0); file.setData(payload); file.open(QIODevice::ReadOnly);
        QVERIFY(!parser->parse(file, data, &error)); QVERIFY(error.contains(QStringLiteral("时间粒度")));
    }
};
QTEST_GUILESS_MAIN(TstPbfParser)
#include "tst_pbfparser.moc"
