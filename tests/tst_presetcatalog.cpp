// ============================================================================
// tst_presetcatalog.cpp —— 地物预设数据层的规则测试
// 所属：tests
//
// 作用：锁住四类容易回归的规则——内置数据自检、几何筛选、反查打分、换地物时
//       的标签合并（尤其是「用户改过的值不能被吃掉」）。这些都是纯函数，不需要
//       界面，QTEST_GUILESS_MAIN 即可，离屏也能跑。
// 思路：断言尽量写成「业务语言」而不是实现细节，改动内部结构时测试仍然有意义。
// ============================================================================

#include "preset/presetcatalog.h"

#include <QByteArray>
#include <QTest>

using namespace app::preset;

class TestPresetCatalog : public QObject
{
    Q_OBJECT

private slots:
    // ---- 内置数据 ----
    void builtinCatalogLoadsWithoutProblems();
    void builtinCatalogHasFallbackPresets();
    void idsAreUnique();

    // ---- 几何筛选 ----
    void geometryFilterFollowsTool();
    void geometryTextAndIdRoundTrip();

    // ---- 反查 ----
    void identifyWaterWithExtraTags();
    void identifyPrefersMoreSpecificPreset();
    void identifyRejectsUnknownAndEmpty();

    // ---- 合并 ----
    void mergeIntoEmptyTags();
    void mergeRemovesOldPresetTags();
    void mergeProtectsHandEditedTags();
    void mergeKeepsUnrelatedTags();

    // ---- 键值工具 ----
    void setTagValueWritesAndRemoves();
    void validTagKeyRejectsMalformed();

    // ---- 容错 ----
    void parseRejectsBrokenJson();
    void parseSkipsEntriesWithoutId();
};

namespace {

QVector<osm::Tag> tags(std::initializer_list<osm::Tag> items)
{
    QVector<osm::Tag> out;
    for (const osm::Tag &tag : items)
        out.append(tag);
    return out;
}

} // namespace

void TestPresetCatalog::builtinCatalogLoadsWithoutProblems()
{
    QCOMPARE(builtinCatalogError(), QString());
    const Catalog &catalog = builtinCatalog();
    QVERIFY(!catalog.isEmpty());
    QVERIFY2(catalog.presets.size() >= 20, "首批预设至少 20 条");
    QCOMPARE(catalog.problems(), QStringList());
}

void TestPresetCatalog::builtinCatalogHasFallbackPresets()
{
    const Catalog &catalog = builtinCatalog();
    for (const char *id : {"generic-point", "generic-line", "generic-area"}) {
        const Preset *preset = catalog.byId(QString::fromLatin1(id));
        QVERIFY2(preset != nullptr, id);
        QVERIFY2(preset->tags.isEmpty(), "兜底预设不能带固定标签，否则会干扰反查");
    }
}

void TestPresetCatalog::idsAreUnique()
{
    QSet<QString> seen;
    for (const Preset &preset : builtinCatalog().presets) {
        QVERIFY2(!seen.contains(preset.id), qPrintable(preset.id));
        seen.insert(preset.id);
    }
}

void TestPresetCatalog::geometryFilterFollowsTool()
{
    const Catalog &catalog = builtinCatalog();
    const auto areaPresets = catalog.forGeometry(1, true);
    const auto linePresets = catalog.forGeometry(1, false);
    const auto pointPresets = catalog.forGeometry(0, false);

    QVERIFY(!areaPresets.isEmpty());
    QVERIFY(!linePresets.isEmpty());
    QVERIFY(!pointPresets.isEmpty());
    for (const Preset *preset : areaPresets)
        QVERIFY2(preset->supports(1, true), qPrintable(preset->id));
    // 河流是线地物，不能出现在面工具候选里
    for (const Preset *preset : areaPresets)
        QVERIFY(preset->id != QStringLiteral("river"));
    for (const Preset *preset : linePresets)
        QVERIFY(preset->id != QStringLiteral("water"));
    for (const Preset *preset : pointPresets)
        QVERIFY(preset->id != QStringLiteral("building"));
}

void TestPresetCatalog::geometryTextAndIdRoundTrip()
{
    QCOMPARE(geometryText(Area), QStringLiteral("面"));
    QCOMPARE(geometryFromId(QStringLiteral("line")), quint8(Line));
    QCOMPARE(geometryFromId(QStringLiteral("point")), quint8(Point));
    QCOMPARE(geometryFromId(QStringLiteral("area")), quint8(Area));
    QCOMPARE(geometryFromId(QStringLiteral("line-area")), quint8(LineOrArea));
    QCOMPARE(geometryId(quint8(LineOrArea)), QStringLiteral("line-area"));
    QCOMPARE(geometryFromId(QStringLiteral("??")), quint8(0));
}

void TestPresetCatalog::identifyWaterWithExtraTags()
{
    const Catalog &catalog = builtinCatalog();
    double confidence = 0.0;
    const Preset *preset = catalog.identify(
        tags({{QStringLiteral("natural"), QStringLiteral("water")},
              {QStringLiteral("name"), QStringLiteral("东湖")},
              {QStringLiteral("source"), QStringLiteral("survey")}}),
        &confidence);
    QVERIFY(preset != nullptr);
    QCOMPARE(preset->id, QStringLiteral("water"));
    QVERIFY2(confidence >= kIdentifyThreshold, "带额外标签时仍应认得出来");
}

void TestPresetCatalog::identifyPrefersMoreSpecificPreset()
{
    const Catalog &catalog = builtinCatalog();
    // natural=wood 只有「树丛」有；不能被「林地」(landuse=forest) 抢走
    const Preset *preset = catalog.identify(tags({{QStringLiteral("natural"), QStringLiteral("wood")}}));
    QVERIFY(preset != nullptr);
    QCOMPARE(preset->id, QStringLiteral("wood"));

    // building=house 与「建筑物」的 building=yes 同键不同值：认得出来但不是满置信
    double confidence = 0.0;
    const Preset *building = catalog.identify(
        tags({{QStringLiteral("building"), QStringLiteral("house")}}), &confidence);
    QVERIFY(building != nullptr);
    QCOMPARE(building->id, QStringLiteral("building"));
    QVERIFY2(confidence < 1.0, "同键不同值不能算完全匹配");
}

void TestPresetCatalog::identifyRejectsUnknownAndEmpty()
{
    const Catalog &catalog = builtinCatalog();
    double confidence = -1;
    QCOMPARE(catalog.identify({}, &confidence), static_cast<const Preset *>(nullptr));
    QCOMPARE(confidence, 0.0);

    const Preset *unknown = catalog.identify(tags({{QStringLiteral("name"), QStringLiteral("x")}}),
                                             &confidence);
    QCOMPARE(unknown, static_cast<const Preset *>(nullptr));
    QVERIFY2(confidence <= kIdentifyThreshold, "只有一个 name 不该被认成某个地物");
}

void TestPresetCatalog::mergeIntoEmptyTags()
{
    const Catalog &catalog = builtinCatalog();
    const MergeResult result = mergePreset(catalog.byId(QStringLiteral("water")), nullptr, {});
    QCOMPARE(tagValue(result.tags, QStringLiteral("natural")), QStringLiteral("water"));
    QVERIFY(result.notes.isEmpty());
}

void TestPresetCatalog::mergeRemovesOldPresetTags()
{
    const Catalog &catalog = builtinCatalog();
    const Preset *water = catalog.byId(QStringLiteral("water"));
    const Preset *forest = catalog.byId(QStringLiteral("forest"));
    QVERIFY(water && forest);

    const auto current = tags({{QStringLiteral("natural"), QStringLiteral("water")},
                               {QStringLiteral("name"), QStringLiteral("东湖")}});
    const MergeResult result = mergePreset(forest, water, current);
    QCOMPARE(tagValue(result.tags, QStringLiteral("natural")), QString());
    QCOMPARE(tagValue(result.tags, QStringLiteral("landuse")), QStringLiteral("forest"));
    QCOMPARE(tagValue(result.tags, QStringLiteral("name")), QStringLiteral("东湖"));
    QVERIFY(result.notes.isEmpty());
}

void TestPresetCatalog::mergeProtectsHandEditedTags()
{
    const Catalog &catalog = builtinCatalog();
    const Preset *building = catalog.byId(QStringLiteral("building"));
    const Preset *forest = catalog.byId(QStringLiteral("forest"));
    QVERIFY(building && forest);

    // 用户把 building=yes 改成 building=house，换地物时不能被顺手删掉
    const auto current = tags({{QStringLiteral("building"), QStringLiteral("house")}});
    const MergeResult result = mergePreset(forest, building, current);
    QCOMPARE(tagValue(result.tags, QStringLiteral("building")), QStringLiteral("house"));
    QCOMPARE(tagValue(result.tags, QStringLiteral("landuse")), QStringLiteral("forest"));
    QCOMPARE(result.notes.size(), 1);
}

void TestPresetCatalog::mergeKeepsUnrelatedTags()
{
    const Catalog &catalog = builtinCatalog();
    const MergeResult result = mergePreset(
        catalog.byId(QStringLiteral("river")), nullptr,
        tags({{QStringLiteral("name"), QStringLiteral("长江")},
              {QStringLiteral("source"), QStringLiteral("bing")},
              {QStringLiteral("waterway"), QStringLiteral("stream")}}));
    // 新建场景（previous 为空）不动已有键，只追加预设固定键；同键以预设为准
    QCOMPARE(tagValue(result.tags, QStringLiteral("waterway")), QStringLiteral("river"));
    QCOMPARE(tagValue(result.tags, QStringLiteral("name")), QStringLiteral("长江"));
    QCOMPARE(tagValue(result.tags, QStringLiteral("source")), QStringLiteral("bing"));
}

void TestPresetCatalog::setTagValueWritesAndRemoves()
{
    QVector<osm::Tag> list;
    QVERIFY(setTagValue(list, QStringLiteral("natural"), QStringLiteral("water")));
    QCOMPARE(list.size(), 1);
    QVERIFY(!setTagValue(list, QStringLiteral("natural"), QStringLiteral("water")));
    QVERIFY(setTagValue(list, QStringLiteral("natural"), QString()));
    QVERIFY(list.isEmpty());
}

void TestPresetCatalog::validTagKeyRejectsMalformed()
{
    QVERIFY(validTagKey(QStringLiteral("natural")));
    QVERIFY(!validTagKey(QString()));
    QVERIFY(!validTagKey(QStringLiteral("na tural")));
    QVERIFY(!validTagKey(QStringLiteral("natural=water")));
}

void TestPresetCatalog::parseRejectsBrokenJson()
{
    QString error;
    const Catalog catalog = parseCatalog(QByteArrayLiteral("{ not json"), &error);
    QVERIFY(catalog.isEmpty());
    QVERIFY(!error.isEmpty());

    const Catalog noPresets = parseCatalog(QByteArrayLiteral("{\"version\":1}"), &error);
    QVERIFY(noPresets.isEmpty());
    QVERIFY(!error.isEmpty());
}

void TestPresetCatalog::parseSkipsEntriesWithoutId()
{
    const QByteArray json = QByteArrayLiteral(
        "{\"presets\":[{\"name\":\"无 id\"},{\"id\":\"lone\",\"name\":\"孤独\","
        "\"geometry\":[\"point\"],\"tags\":{}}]}");
    QString error;
    const Catalog catalog = parseCatalog(json, &error);
    QCOMPARE(error, QString());
    QCOMPARE(catalog.presets.size(), 1);
    QCOMPARE(catalog.presets.first().id, QStringLiteral("lone"));
}

QTEST_GUILESS_MAIN(TestPresetCatalog)
#include "tst_presetcatalog.moc"
