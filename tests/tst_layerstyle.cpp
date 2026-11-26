// ============================================================================
// tst_layerstyle.cpp —— 图层样式（符号系统）的单元测试
//
// 覆盖：
//   · 内置默认样式与改版前的硬编码配色一致（回归保护：老用户不该看到地图变色）
//   · JSON 往返（工程文件持久化）与脏数据的宽容回退（样式坏了不能打不开工程）
//   · 预设查找、未自定义时跟随主题、自定义后不再跟随
//   · 属性对话框能离屏构建、分类表与样式集下拉数量正确、预览图非空
// ============================================================================

#include "layerstyle.h"
#include "mapscene.h"
#include "ui/dialogs/layerpropertiesdialog.h"

#include <QComboBox>
#include <QDir>
#include <QImage>
#include <QJsonArray>
#include <QLabel>
#include <QTabWidget>
#include <QTableWidget>
#include <QTreeWidget>
#include <QPushButton>
#include <QtTest>

#include <memory>

namespace {

// 类别口径必须与 MapFeature::Style 一一对应：渲染器直接拿 int(feature.style)
// 当下标访问样式数组，两处一旦错位，地图会按错误的类别取颜色。
static_assert(int(app::MapFeature::MajorRoad) + 1 == app::kStyleCategoryCount,
              "样式类别数量与 MapFeature::Style 不一致");

app::MapScene sceneWithOneOfEach()
{
    app::MapScene scene;
    osm::Bounds bounds;
    bounds.minLon = 0.0;
    bounds.minLat = 0.0;
    bounds.maxLon = 1.0;
    bounds.maxLat = 1.0;
    bounds.valid = true;
    scene.bounds = bounds;
    for (int style = 0; style < app::kStyleCategoryCount; ++style) {
        app::MapFeature feature;
        feature.id = style + 1;
        feature.style = app::MapFeature::Style(style);
        feature.area = style <= 3;
        QPainterPath path;
        path.addRect(QRectF(0.1 * style, 0.1 * style, 0.2, 0.2));
        feature.path = path;
        feature.bounds = path.boundingRect();
        scene.features.append(feature);
    }
    scene.points.append(QPointF(0.5, 0.5));
    scene.pointIds.append(99);
    return scene;
}

} // namespace

class TstLayerStyle : public QObject
{
    Q_OBJECT
private slots:
    void defaultsMatchLegacyPalette();
    void jsonRoundTrip();
    void jsonToleratesGarbage();
    void presetsAreStable();
    void resolveFollowsThemeUntilCustomized();
    void withSymbolOnlyTouchesOneCategory();
    void dialogBuildsAndPreviews();
};

void TstLayerStyle::defaultsMatchLegacyPalette()
{
    const app::LayerStyle light = app::defaultLayerStyle(false);
    QCOMPARE(int(light.mode), int(app::SymbolMode::Categorized));
    QVERIFY(light.presetId.isEmpty());
    QVERIFY(!light.customized);
    // 改版前：用地填充 #d8e8cb、描边 #c4d3b9（#d8e8cb 的 darker(110)）
    QCOMPARE(light.categories[0].fill.name(), QColor("#d8e8cb").name());
    QCOMPARE(light.categories[0].stroke.name(), QColor("#c4d3b9").name());
    QVERIFY(light.categories[0].filled);
    // 主干道 2.5px、道路 1.6px、其余 0.8px —— 与写死的 widths 数组一致
    QCOMPARE(light.categories[7].width, 2.5);
    QCOMPARE(light.categories[6].width, 1.6);
    QCOMPARE(light.categories[3].width, 0.8);
    QVERIFY(!light.categories[7].filled);
    // 点符号是深青灰，直径 2px（旧代码是半径 1px 的实心圆）
    QCOMPARE(light.point.stroke.name(), QColor("#487c95").name());
    QCOMPARE(light.point.pointSize, 2.0);
    // 深色主题走另一套配色，但结构与尺寸不变
    const app::LayerStyle dark = app::defaultLayerStyle(true);
    QCOMPARE(dark.categories[0].fill.name(), QColor("#294339").name());
    QCOMPARE(dark.categories[7].width, 2.5);
    QVERIFY(light != dark);
}

void TstLayerStyle::jsonRoundTrip()
{
    app::LayerStyle style = app::defaultLayerStyle(false);
    style.mode = app::SymbolMode::Single;
    style.presetId = QStringLiteral("osm-carto");
    style.customized = true;
    style.legendLabel = QStringLiteral("主干路");
    style.description = QStringLiteral("测试用说明");
    style.opacity = 0.42;
    style.minZoom = 2.5;
    style.maxZoom = 40.0;
    style.single.stroke = QColor("#123456");
    style.single.width = 3.25;
    style.single.lineStyle = Qt::DashDotLine;
    style.single.filled = true;
    style.single.fill = QColor("#abcdef");
    style.point.pointSize = 5.5;
    style.categories[2].visible = false;
    style.categories[4].stroke = QColor("#00ff00");

    const app::LayerStyle parsed = app::LayerStyle::fromJson(style.toJson());
    QVERIFY2(parsed == style, "样式 JSON 往返后必须完全相等");
    QCOMPARE(parsed.toJson(), style.toJson());
}

void TstLayerStyle::jsonToleratesGarbage()
{
    // 空对象：回退到内置默认，而不是抛错或产生无效颜色
    const app::LayerStyle empty = app::LayerStyle::fromJson(QJsonObject());
    QVERIFY(empty == app::defaultLayerStyle(false));

    // 越界值被夹住、坏颜色被忽略、未知字段被忽略
    QJsonObject object;
    object.insert(QStringLiteral("mode"), QStringLiteral("收拾一下"));
    object.insert(QStringLiteral("opacity"), 17.0);
    object.insert(QStringLiteral("minZoom"), -5.0);
    object.insert(QStringLiteral("preset"), 42);
    object.insert(QStringLiteral("unknownField"), QStringLiteral("x"));
    QJsonObject symbol;
    symbol.insert(QStringLiteral("stroke"), QStringLiteral("not-a-color"));
    symbol.insert(QStringLiteral("width"), -3.0);
    symbol.insert(QStringLiteral("lineStyle"), QStringLiteral("wavy"));
    object.insert(QStringLiteral("single"), symbol);
    QJsonArray categories;
    categories.append(QJsonValue());  // 非对象元素
    categories.append(symbol);
    object.insert(QStringLiteral("categories"), categories);

    const app::LayerStyle parsed = app::LayerStyle::fromJson(object);
    const app::LayerStyle fallback = app::defaultLayerStyle(false);
    QCOMPARE(int(parsed.mode), int(app::SymbolMode::Categorized));   // 未知值 → 默认口径
    QCOMPARE(parsed.opacity, 1.0);                                   // 17.0 → 夹到 1.0
    QCOMPARE(parsed.minZoom, 0.0);
    QVERIFY(parsed.presetId.isEmpty());
    QCOMPARE(parsed.single.stroke.name(), fallback.single.stroke.name());
    QCOMPARE(parsed.single.width, 0.1);          // 线宽下限
    QCOMPARE(parsed.single.lineStyle, Qt::SolidLine);
    QCOMPARE(parsed.categories[0], fallback.categories[0]);  // 非对象元素被跳过
}

void TstLayerStyle::presetsAreStable()
{
    const auto presets = app::stylePresets(false);
    QVERIFY(presets.size() >= 5);
    QVERIFY(presets.first().id.isEmpty());                    // 第一项是内置默认
    QStringList ids;
    for (const auto &preset : presets) {
        QVERIFY(!preset.name.isEmpty());
        QVERIFY(!preset.attribution.isEmpty());   // 开源样式必须带上出处
        ids.append(preset.id);
    }
    ids.removeDuplicates();
    QCOMPARE(ids.size(), presets.size());

    bool found = true;
    const app::LayerStyle carto = app::presetStyle(QStringLiteral("osm-carto"), false, &found);
    QVERIFY(found);
    QCOMPARE(carto.categories[1].fill.name(), QColor("#aad3df").name());
    const app::LayerStyle darkMatter = app::presetStyle(QStringLiteral("dark-matter"), true);
    QVERIFY(darkMatter.categories[1].fill.lightness() < 80);

    // 未知 id：返回内置默认并明确告知没找到
    found = true;
    const app::LayerStyle missing = app::presetStyle(QStringLiteral("does-not-exist"), false, &found);
    QVERIFY(!found);
    QVERIFY(missing == app::defaultLayerStyle(false));
}

void TstLayerStyle::resolveFollowsThemeUntilCustomized()
{
    // 未自定义的默认样式：跟随主题
    app::LayerStyle style = app::defaultLayerStyle(false);
    QCOMPARE(app::resolveLayerStyle(style, true).categories[0].fill.name(),
             QColor("#294339").name());
    QCOMPARE(app::resolveLayerStyle(style, false).categories[0].fill.name(),
             QColor("#d8e8cb").name());

    // 自定义之后：用户挑的颜色不会被主题换掉
    style.categories[0].fill = QColor("#ff0000");
    style.customized = true;
    QCOMPARE(app::resolveLayerStyle(style, true).categories[0].fill.name(),
             QColor("#ff0000").name());

    // 选了预设但没改过具体值：仍按预设解析，同时保留口径与图例
    app::LayerStyle preset = app::presetStyle(QStringLiteral("positron"), false);
    preset.mode = app::SymbolMode::Single;
    preset.legendLabel = QStringLiteral("底图");
    const app::LayerStyle resolved = app::resolveLayerStyle(preset, true);
    QCOMPARE(int(resolved.mode), int(app::SymbolMode::Single));
    QCOMPARE(resolved.legendLabel, QStringLiteral("底图"));
    QCOMPARE(resolved.presetId, QStringLiteral("positron"));
    QCOMPARE(resolved.categories[1].fill.name(), QColor("#d4dadc").name());
}

void TstLayerStyle::withSymbolOnlyTouchesOneCategory()
{
    const app::LayerStyle base = app::defaultLayerStyle(false);
    app::StyleSymbol symbol = base.categories[6];
    symbol.width = 9.0;
    const app::LayerStyle updated = app::withSymbol(base, 6, symbol);
    QCOMPARE(updated.categories[6].width, 9.0);
    QCOMPARE(updated.categories[5].width, base.categories[5].width);
    QCOMPARE(updated.categories[7].width, base.categories[7].width);
    // 非法下标不改任何东西，也不崩溃
    QVERIFY(app::withSymbol(base, 99, symbol) == base);
}

void TstLayerStyle::dialogBuildsAndPreviews()
{
    app::LayerPropertiesInput input;
    input.id = QStringLiteral("demo");
    input.name = QStringLiteral("sample.osm");
    input.sourceText = QStringLiteral("D:/data/sample.osm");
    input.kindText = QStringLiteral("OSM 文件");
    input.geometryType = QStringLiteral("点 / 线 / 面");
    input.featureCount = 9;
    input.style = app::defaultLayerStyle(false);
    const auto scene = std::make_shared<app::MapScene>(sceneWithOneOfEach());
    input.scene = scene;
    input.bounds = scene->bounds;
    input.crsAuthId = QStringLiteral("EPSG:4326");
    input.canReproject = true;
    input.fieldNames = { QStringLiteral("highway"), QStringLiteral("building"),
                         QStringLiteral("natural"), QStringLiteral("name") };
    input.fieldDetails = { QStringLiteral("标签键，出现 12 次"), QStringLiteral("标签键，出现 8 次"),
                           QStringLiteral("标签键，出现 5 次"), QStringLiteral("标签键，出现 4 次") };

    app::LayerPropertiesDialog dialog(input, false);
    dialog.resize(860, 700);
    auto *tabs = dialog.findChild<QTabWidget *>(QStringLiteral("LayerPropertiesTabs"));
    QVERIFY(tabs);
    QCOMPARE(tabs->count(), 5);
    QCOMPARE(tabs->tabText(3), QStringLiteral("符号系统"));
    tabs->setCurrentIndex(3);

    auto *presets = dialog.findChild<QComboBox *>(QStringLiteral("LayerStylePreset"));
    QVERIFY(presets);
    QCOMPARE(presets->count(), app::stylePresets(false).size());
    QVERIFY(!dialog.findChild<QLabel *>(QStringLiteral("LayerStyleAttribution"))->text().isEmpty());

    auto *table = dialog.findChild<QTableWidget *>(QStringLiteral("LayerCategoryTable"));
    QVERIFY(table);
    QCOMPARE(table->rowCount(), app::kStyleCategoryCount);
    QCOMPARE(table->item(7, 0)->text(), QStringLiteral("主干道"));

    auto *modes = dialog.findChild<QTreeWidget *>(QStringLiteral("LayerSymbolModeTree"));
    QVERIFY(modes);
    QCOMPARE(modes->topLevelItemCount(), 1);
    QCOMPARE(modes->topLevelItem(0)->childCount(), 2);

    // 切到「单一符号」：分类表隐藏，样式本身不变
    modes->setCurrentItem(modes->topLevelItem(0)->child(0));
    QCOMPARE(int(dialog.style().mode), int(app::SymbolMode::Single));
    QVERIFY(table->isHidden());

    // 换样式集：颜色跟着变，口径保持「单一符号」
    modes->setCurrentItem(modes->topLevelItem(0)->child(1));
    presets->setCurrentIndex(1);   // OSM Carto
    QCOMPARE(dialog.style().presetId, QStringLiteral("osm-carto"));
    QCOMPARE(dialog.style().categories[1].fill.name(), QColor("#aad3df").name());
    QCOMPARE(int(dialog.style().mode), int(app::SymbolMode::Categorized));

    // 坐标参考系统：显示当前 CRS，可换目标坐标系预览坐标，并请求重投影
    auto *crsCombo = dialog.findChild<QComboBox *>(QStringLiteral("LayerCrsCombo"));
    auto *crsPreview = dialog.findChild<QLabel *>(QStringLiteral("LayerCrsPreview"));
    auto *crsApply = dialog.findChild<QPushButton *>(QStringLiteral("ReprojectLayerFromProperties"));
    QVERIFY(crsCombo && crsPreview && crsApply);
    QVERIFY(crsCombo->findData(QStringLiteral("EPSG:3857")) >= 0);
    QVERIFY(crsCombo->findData(QStringLiteral("EPSG:32650")) >= 0);
    QVERIFY(crsCombo->findData(QStringLiteral("EPSG:4547")) >= 0);
    QVERIFY(crsCombo->findData(QStringLiteral("GCJ02")) >= 0);
    QCOMPARE(crsCombo->currentData().toString(), QStringLiteral("EPSG:4326"));
    QVERIFY(!crsApply->isEnabled());   // 当前就是 WGS84，没有可转换的内容
    crsCombo->setCurrentIndex(crsCombo->findData(QStringLiteral("EPSG:3857")));
    QVERIFY(crsPreview->text().contains(QStringLiteral("E ")));
    QVERIFY(crsApply->isEnabled());
    crsCombo->setCurrentIndex(crsCombo->findData(QStringLiteral("GCJ02")));
    QVERIFY(crsPreview->text().contains(QStringLiteral("经度")));
    crsCombo->setCurrentIndex(crsCombo->findData(QStringLiteral("EPSG:3857")));
    crsApply->click();
    QCOMPARE(dialog.requestedCrs(), QStringLiteral("EPSG:3857"));
    QVERIFY(dialog.crsReprojectRequested());

    // 预览图必须画得出来（非空、尺寸正确），否则说不上「所见即所得」
    dialog.show();
    QVERIFY(QTest::qWaitForWindowExposed(&dialog));
    const QImage shot = dialog.grab().toImage();
    QVERIFY(!shot.isNull());
    const double ratio = dialog.devicePixelRatioF();
    QCOMPARE(shot.size(), QSize(qRound(dialog.width() * ratio), qRound(dialog.height() * ratio)));
    QVERIFY(shot.save(QDir::temp().filePath(QStringLiteral("osm_wb_layer_properties.png"))));
}

QTEST_MAIN(TstLayerStyle)
#include "tst_layerstyle.moc"
