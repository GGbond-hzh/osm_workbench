// ============================================================================
// tst_xmlparser.cpp —— XML 解析器单元测试（Qt Test）
// 所属：tests（经 ctest 运行，链接 osm_core）
//
// 作用：覆盖正常文档解析、空文档、损坏 XML 报错、node 缺 lat/lon 报错、
//       bounds 解析与无 <bounds> 时的范围推导、取消生效、进度必达 100%。
// 思路：用 QBuffer + 内嵌 XML 字符串喂给 XmlOsmParser，不依赖磁盘文件；
//       取消与进度通过回调参数断言。
// 调用：由 tests/CMakeLists.txt 注册为 ctest 用例。
// ============================================================================

#include "data/osm/osmdata.h"
#include "io/parser/xmlparser.h"

#include <QBuffer>
#include <QtTest>

using QL1S = QLatin1String;

namespace {
const QByteArray kValidDoc = R"(<?xml version="1.0" encoding="UTF-8"?>
<osm version="0.6" generator="test">
  <bounds minlat="39.90" minlon="116.39" maxlat="39.92" maxlon="116.41"/>
  <node id="1001" lat="39.905" lon="116.397">
    <tag k="name" v="天安门广场"/>
    <tag k="highway" v="crossing"/>
  </node>
  <node id="1002" lat="39.906" lon="116.398"><tag k="highway" v="traffic_signals"/></node>
  <node id="1003" lat="39.907" lon="116.399"/>
  <way id="2001">
    <nd ref="1001"/><nd ref="1002"/><nd ref="1003"/>
    <tag k="highway" v="residential"/>
    <tag k="name" v="测试路"/>
  </way>
  <relation id="3001">
    <member type="way" ref="2001" role="outer"/>
    <member type="node" ref="1001" role="admin_centre"/>
    <tag k="type" v="multipolygon"/>
  </relation>
</osm>)";

bool parseOrFail(const QByteArray &xml, osm::OsmData *out, QString *errorOut = nullptr)
{
    QBuffer buffer;
    buffer.setData(xml);
    if (!buffer.open(QIODevice::ReadOnly))
        return false;
    osm::XmlOsmParser parser;
    QString error;
    const bool result = parser.parse(buffer, *out, &error);
    if (errorOut)
        *errorOut = error;
    return result;
}
} // namespace

class TstXmlParser : public QObject
{
    Q_OBJECT
private slots:
    void parsesValidDocument();
    void parsesEmptyDocument();
    void rejectsMalformedXml();
    void rejectsNodeWithoutLatLon();
    void reportsBounds();
    void derivesBoundsWithoutBoundsTag();
    void cancelStopsParsing();
    void reportsProgressToCompletion();
};

void TstXmlParser::parsesValidDocument()
{
    osm::OsmData data;
    QString err;
    QVERIFY2(parseOrFail(kValidDoc, &data, &err), qPrintable(err));
    QCOMPARE(data.nodes.size(), 3);
    QCOMPARE(data.ways.size(), 1);
    QCOMPARE(data.relations.size(), 1);

    const osm::Node &n = data.nodes.value(1001);
    QCOMPARE(n.lat, 39.905);
    QCOMPARE(n.lon, 116.397);
    QCOMPARE(n.tags.size(), 2);
    QCOMPARE(n.tags.first().key, QStringLiteral("name"));

    const osm::Way &w = data.ways.value(2001);
    QCOMPARE(w.nodeIds, (QVector<qint64>{1001, 1002, 1003}));
    QCOMPARE(w.tags.size(), 2);

    const osm::Relation &r = data.relations.value(3001);
    QCOMPARE(r.members.size(), 2);
    QCOMPARE(r.members.first().type, osm::RelationMember::Type::Way);
    QCOMPARE(r.members.first().ref, qint64(2001));
    QCOMPARE(r.members.first().role, QStringLiteral("outer"));
    QCOMPARE(r.members.last().type, osm::RelationMember::Type::Node);
    QCOMPARE(r.tags.first().key, QStringLiteral("type"));
}

void TstXmlParser::parsesEmptyDocument()
{
    osm::OsmData data;
    QString err;
    QVERIFY2(parseOrFail("<osm version=\"0.6\"></osm>", &data, &err), qPrintable(err));
    QVERIFY(data.isEmpty());
}

void TstXmlParser::rejectsMalformedXml()
{
    bool ok = true;
    const QByteArray malformed = "<osm><node id=\"1\" lat=\"1\" lon=\"1\"></osm>";
    QBuffer buffer;
    buffer.setData(malformed);
    buffer.open(QIODevice::ReadOnly);
    osm::XmlOsmParser parser;
    osm::OsmData data;
    QString error;
    ok = parser.parse(buffer, data, &error);
    QVERIFY(!ok);
    QVERIFY(!error.isEmpty());
}

void TstXmlParser::rejectsNodeWithoutLatLon()
{
    bool ok = true;
    QBuffer buffer;
    buffer.setData("<osm><node id=\"1\"/></osm>");
    buffer.open(QIODevice::ReadOnly);
    osm::XmlOsmParser parser;
    osm::OsmData data;
    QString error;
    ok = parser.parse(buffer, data, &error);
    QVERIFY(!ok);
    QVERIFY(error.contains(QL1S("lat")));
}

void TstXmlParser::reportsBounds()
{
    osm::OsmData data;
    QString err;
    QVERIFY2(parseOrFail(kValidDoc, &data, &err), qPrintable(err));
    QVERIFY(data.bounds.valid);
    QCOMPARE(data.bounds.minLat, 39.90);
    QCOMPARE(data.bounds.maxLat, 39.92);
}

// 没有 <bounds> 的文档（PBF 与部分导出工具都不写）范围由节点极值推出。
// 注意上面的 reportsBounds()：文档带 <bounds> 时声明值优先，推导不覆盖它。
void TstXmlParser::derivesBoundsWithoutBoundsTag()
{
    const QByteArray doc = R"(<?xml version="1.0" encoding="UTF-8"?>
<osm version="0.6" generator="test">
  <node id="1" lat="30.50" lon="114.20"/>
  <node id="2" lat="31.50" lon="115.80"/>
  <node id="3" lat="30.90" lon="114.80"/>
</osm>)";
    osm::OsmData data;
    QString err;
    QVERIFY2(parseOrFail(doc, &data, &err), qPrintable(err));
    QVERIFY(data.bounds.valid);
    QCOMPARE(data.bounds.minLat, 30.50);
    QCOMPARE(data.bounds.maxLat, 31.50);
    QCOMPARE(data.bounds.minLon, 114.20);
    QCOMPARE(data.bounds.maxLon, 115.80);
}

void TstXmlParser::cancelStopsParsing()
{
    QBuffer buffer;
    buffer.setData(kValidDoc);
    buffer.open(QIODevice::ReadOnly);
    osm::XmlOsmParser parser;
    osm::OsmData data;
    QString error;
    std::atomic_bool cancel{true};
    const bool ok = parser.parse(buffer, data, &error, {}, &cancel);
    QVERIFY(!ok);
    QCOMPARE(error, QStringLiteral("解析已取消"));
}

void TstXmlParser::reportsProgressToCompletion()
{
    QBuffer buffer;
    buffer.setData(kValidDoc);
    buffer.open(QIODevice::ReadOnly);
    osm::XmlOsmParser parser;
    osm::OsmData data;
    QString error;
    QVector<double> progress;
    const bool ok = parser.parse(buffer, data, &error,
                                 [&progress](double p) { progress.append(p); });
    QVERIFY(ok);
    QVERIFY(!progress.isEmpty());
    QCOMPARE(progress.last(), 1.0);
    for (int i = 1; i < progress.size(); ++i)
        QVERIFY(progress[i] >= progress[i - 1]);
}

QTEST_APPLESS_MAIN(TstXmlParser)
#include "tst_xmlparser.moc"
