// ============================================================================
// tst_io.cpp —— IO 层单元测试（Qt Test）：.osmx 往返 + JSON 导出
// 所属：tests（经 ctest 运行，链接 osm_core）
//
// 作用：覆盖 .osmx 二进制往返无损、空数据往返、坏 magic / 坏版本拒绝；
//       .osmx 汇总模式读取（只计数与标签频次、不保留要素）、读取进度必达
//       100%、读取取消；JSON 含全部元素（按 id 查找，不依赖 QHash 迭代顺序）、
//       JSON 进度必达 100%、JSON 取消停止写出。
// 思路：写入 QBuffer 内存缓冲后读回比对，零文件依赖。
// 调用：由 tests/CMakeLists.txt 注册为 ctest 用例。
// ============================================================================

#include "io/format/osmbinaryreader.h"
#include "io/format/osmbinarywriter.h"
#include "io/format/osmjsonexporter.h"
#include "data/osm/osmdata.h"

#include <QBuffer>
#include <QJsonDocument>
#include <QJsonObject>
#include <QtTest>

using QL1S = QLatin1String;

namespace {

osm::OsmData makeSampleData()
{
    osm::OsmData data;
    data.sourceFile = QStringLiteral("test.osm");
    data.bounds = osm::Bounds{true, 39.0, 116.0, 40.0, 117.0};

    osm::Node n1;
    n1.id = 1;
    n1.lat = 39.9;
    n1.lon = 116.4;
    n1.tags = {{QStringLiteral("name"), QStringLiteral("测试点")},
               {QStringLiteral("highway"), QStringLiteral("bus_stop")}};
    data.nodes.insert(1, n1);

    osm::Node n2;
    n2.id = 2;
    n2.lat = 39.91;
    n2.lon = 116.41;
    data.nodes.insert(2, n2);

    osm::Way w;
    w.id = 10;
    w.nodeIds = {1, 2};
    w.tags = {{QStringLiteral("highway"), QStringLiteral("residential")}};
    data.ways.insert(10, w);

    osm::Relation r;
    r.id = 100;
    r.members = {{osm::RelationMember::Type::Way, 10, QStringLiteral("outer")},
                 {osm::RelationMember::Type::Node, 1, QStringLiteral("admin_centre")}};
    r.tags = {{QStringLiteral("type"), QStringLiteral("multipolygon")}};
    data.relations.insert(100, r);
    return data;
}

bool writeBinary(const osm::OsmData &data, QByteArray *out, QString *errorOut = nullptr)
{
    QBuffer buffer(out);
    if (!buffer.open(QIODevice::WriteOnly))
        return false;
    QString error;
    const bool ok = osm::io::OsmBinaryWriter().write(buffer, data, &error);
    if (errorOut)
        *errorOut = error;
    return ok;
}

} // namespace

class TstIo : public QObject
{
    Q_OBJECT
private slots:
    void binaryRoundtrip();
    void binaryEmptyRoundtrip();
    void rejectsBadMagic();
    void rejectsBadVersion();
    void jsonContainsAllElements();
    void jsonReportsProgressToCompletion();
    void jsonCancelStopsWriting();
    void binarySummaryReadCountsOnly();
    void binaryReadReportsProgressToCompletion();
    void binaryReadCancelStops();
};

void TstIo::binaryRoundtrip()
{
    const osm::OsmData source = makeSampleData();
    QByteArray bytes;
    QString err;
    QVERIFY2(writeBinary(source, &bytes, &err), qPrintable(err));

    QBuffer buffer;
    buffer.setData(bytes);
    QVERIFY(buffer.open(QIODevice::ReadOnly));
    osm::OsmData out;
    QVERIFY2(osm::io::OsmBinaryReader().read(buffer, out, &err), qPrintable(err));

    QCOMPARE(out.sourceFile, source.sourceFile);
    QVERIFY(out.bounds.valid);
    QCOMPARE(out.bounds.minLat, source.bounds.minLat);
    QCOMPARE(out.bounds.maxLon, source.bounds.maxLon);
    QCOMPARE(out.nodes.size(), 2);
    QCOMPARE(out.ways.size(), 1);
    QCOMPARE(out.relations.size(), 1);

    const osm::Node &n = out.nodes.value(1);
    QCOMPARE(n.lat, 39.9);
    QCOMPARE(n.tags.size(), 2);
    QCOMPARE(n.tags.last().value, QStringLiteral("bus_stop"));

    QCOMPARE(out.ways.value(10).nodeIds, (QVector<qint64>{1, 2}));
    QCOMPARE(out.relations.value(100).members.first().ref, qint64(10));
    QCOMPARE(out.relations.value(100).members.first().type, osm::RelationMember::Type::Way);
}

void TstIo::binaryEmptyRoundtrip()
{
    osm::OsmData empty;
    QByteArray bytes;
    QString err;
    QVERIFY2(writeBinary(empty, &bytes, &err), qPrintable(err));
    QBuffer buffer;
    buffer.setData(bytes);
    buffer.open(QIODevice::ReadOnly);
    osm::OsmData out;
    QVERIFY2(osm::io::OsmBinaryReader().read(buffer, out, &err), qPrintable(err));
    QVERIFY(out.isEmpty());
    QVERIFY(!out.bounds.valid);
}

void TstIo::rejectsBadMagic()
{
    QByteArray bytes;
    QString err;
    QVERIFY(writeBinary(makeSampleData(), &bytes, &err));
    bytes[0] = 'X'; // 破坏 magic
    QBuffer buffer;
    buffer.setData(bytes);
    buffer.open(QIODevice::ReadOnly);
    osm::OsmData out;
    QVERIFY(!osm::io::OsmBinaryReader().read(buffer, out, &err));
    QVERIFY(err.contains(QL1S("magic")));
}

void TstIo::rejectsBadVersion()
{
    QByteArray bytes;
    QString err;
    QVERIFY(writeBinary(makeSampleData(), &bytes, &err));
    bytes[4] = char(0xFF); // 破坏 version 低位（LittleEndian）
    QBuffer buffer;
    buffer.setData(bytes);
    buffer.open(QIODevice::ReadOnly);
    osm::OsmData out;
    QVERIFY(!osm::io::OsmBinaryReader().read(buffer, out, &err));
    // 注意：QLatin1String 不做 UTF-8 解码，非 ASCII 字面量必须用 QStringLiteral
    QVERIFY2(err.contains(QStringLiteral("版本")), qPrintable(err));
}

void TstIo::jsonContainsAllElements()
{
    QByteArray bytes;
    QBuffer buffer(&bytes);
    QVERIFY(buffer.open(QIODevice::WriteOnly));
    QString error;
    QVERIFY2(osm::io::OsmJsonExporter().write(buffer, makeSampleData(), &error), qPrintable(error));

    QJsonParseError parseError;
    const QJsonDocument doc = QJsonDocument::fromJson(bytes, &parseError);
    QCOMPARE(parseError.error, QJsonParseError::NoError);
    const QJsonObject root = doc.object();
    QCOMPARE(root.value(QL1S("nodes")).toArray().size(), 2);
    QCOMPARE(root.value(QL1S("ways")).toArray().size(), 1);
    QCOMPARE(root.value(QL1S("relations")).toArray().size(), 1);
    // QHash 迭代顺序随机，不能假设数组顺序——按 id 查找
    QJsonObject node;
    const QJsonArray nodeArray = root.value(QL1S("nodes")).toArray();
    for (const QJsonValue &v : nodeArray) {
        if (v.toObject().value(QL1S("id")).toVariant().toLongLong() == 1)
            node = v.toObject();
    }
    QVERIFY(!node.isEmpty());
    QCOMPARE(node.value(QL1S("tags")).toArray().first().toObject().value(QL1S("k")).toString(),
             QStringLiteral("name"));
}

void TstIo::jsonReportsProgressToCompletion()
{
    QByteArray bytes;
    QBuffer buffer(&bytes);
    QVERIFY(buffer.open(QIODevice::WriteOnly));
    QVector<double> progress;
    QString error;
    osm::io::OsmJsonExporter exporter;
    const bool ok = exporter.write(buffer, makeSampleData(), &error,
                                   [&progress](double p) { progress.append(p); });
    QVERIFY2(ok, qPrintable(error));
    QVERIFY(!progress.isEmpty());
    QCOMPARE(progress.last(), 1.0);
    for (int i = 1; i < progress.size(); ++i)
        QVERIFY(progress[i] >= progress[i - 1]);
}

void TstIo::jsonCancelStopsWriting()
{
    QByteArray bytes;
    QBuffer buffer(&bytes);
    QVERIFY(buffer.open(QIODevice::WriteOnly));
    QString error;
    std::atomic_bool cancel{true};
    osm::io::OsmJsonExporter exporter;
    const bool ok = exporter.write(buffer, makeSampleData(), &error, {}, &cancel);
    QVERIFY(!ok);
    QVERIFY(error.contains(QStringLiteral("取消")));
}

void TstIo::binarySummaryReadCountsOnly()
{
    QByteArray bytes;
    QString err;
    QVERIFY2(writeBinary(makeSampleData(), &bytes, &err), qPrintable(err));

    QBuffer buffer;
    buffer.setData(bytes);
    QVERIFY(buffer.open(QIODevice::ReadOnly));
    osm::OsmData out;
    out.summaryOnly = true; // GUI 导入模式：只保留计数与标签频次
    QVERIFY2(osm::io::OsmBinaryReader().read(buffer, out, &err), qPrintable(err));

    // 要素容器为空（内存与数据量解耦），但计数与标签频次完整
    QVERIFY(out.nodes.isEmpty());
    QCOMPARE(out.summaryNodeCount, qint64(2));
    QCOMPARE(out.summaryWayCount, qint64(1));
    QCOMPARE(out.summaryRelationCount, qint64(1));
    QCOMPARE(out.summaryTagKeyCounts.value(QL1S("highway")), qint64(2));
    QCOMPARE(out.summaryTagKeyCounts.value(QL1S("name")), qint64(1));
    QCOMPARE(out.summaryTagKeyCounts.value(QL1S("type")), qint64(1));

    // 头段元信息仍然保留
    QCOMPARE(out.sourceFile, QStringLiteral("test.osm"));
    QVERIFY(out.bounds.valid);
}

void TstIo::binaryReadReportsProgressToCompletion()
{
    QByteArray bytes;
    QString err;
    QVERIFY2(writeBinary(makeSampleData(), &bytes, &err), qPrintable(err));

    QBuffer buffer;
    buffer.setData(bytes);
    QVERIFY(buffer.open(QIODevice::ReadOnly));
    osm::OsmData out;
    QVector<double> progress;
    const bool ok = osm::io::OsmBinaryReader().read(
        buffer, out, &err, [&progress](double p) { progress.append(p); });
    QVERIFY2(ok, qPrintable(err));
    QVERIFY(!progress.isEmpty());
    QCOMPARE(progress.last(), 1.0);
    for (int i = 1; i < progress.size(); ++i)
        QVERIFY(progress[i] >= progress[i - 1]);
}

void TstIo::binaryReadCancelStops()
{
    QByteArray bytes;
    QString err;
    QVERIFY2(writeBinary(makeSampleData(), &bytes, &err), qPrintable(err));

    QBuffer buffer;
    buffer.setData(bytes);
    QVERIFY(buffer.open(QIODevice::ReadOnly));
    osm::OsmData out;
    std::atomic_bool cancel{true};
    const bool ok = osm::io::OsmBinaryReader().read(buffer, out, &err, {}, &cancel);
    QVERIFY(!ok);
    QVERIFY(err.contains(QStringLiteral("取消")));
}

QTEST_APPLESS_MAIN(TstIo)
#include "tst_io.moc"
