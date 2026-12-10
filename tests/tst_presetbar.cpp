// ============================================================================
// tst_presetbar.cpp —— 编辑属性栏的交互规则测试（离屏）
// 所属：tests
//
// 作用：锁住属性栏最容易被改坏的几条：程序同步不写数据、用户选择才写数据、
//       几何筛选、字段控件真的把值写进标签、必填字段有提示。
// 思路：用一个假的 PresetTarget 代替编辑面板，不需要整份 OsmData；界面用
//       -platform offscreen 跑，CI 上也能过。
// ============================================================================

#include "ui/widgets/presetbar.h"
#include "preset/presetcatalog.h"

#include <QCheckBox>
#include <QComboBox>
#include <QLineEdit>
#include <QPointer>
#include <QSignalSpy>
#include <QTest>
#include <QToolButton>

#include <functional>

using namespace app;
using namespace app::preset;

namespace {

class FakeTarget final : public PresetTarget
{
public:
    QVector<osm::Tag> m_tags;
    bool m_new = true;
    // 真实链路里 EditorDock 每次程序写标签都会发 tagsEdited，主窗口随即回调
    // PresetBar::syncFromTags。测试必须复现这个回声，否则测不到「打字时控件
    // 被销毁」「换地物被反查覆盖」这两类只在真机才出现的问题。
    bool m_echo = false;
    std::function<void()> m_onChange;

    QVector<osm::Tag> tags() const override { return m_tags; }
    void setTags(const QVector<osm::Tag> &tags) override { m_tags = tags; notify(); }
    void setTagValue(const QString &key, const QString &value) override
    {
        preset::setTagValue(m_tags, key, value);
        notify();
    }
    bool isNewFeature() const override { return m_new; }

    QString value(const char *key) const { return preset::tagValue(m_tags, QString::fromLatin1(key)); }

private:
    void notify() { if (m_echo && m_onChange) m_onChange(); }
};

} // namespace

class TestPresetBar : public QObject
{
    Q_OBJECT

private slots:
    void init();
    void cleanup();

    void startsOnFallbackPreset();
    void silentSelectionDoesNotWriteTags();
    void userSelectionWritesTags();
    void switchingPresetReplacesFixedTags();
    void switchingPresetKeepsHandEditedTags();
    void syncFromTagsIdentifiesPreset();
    void geometryFiltersCandidates();
    void requiredFieldShowsHint();
    void textFieldWritesTag();
    void enumFieldWritesTag();
    void checkFieldWritesAndClears();
    void newFeatureGetsDefaultValue();
    void disabledWhenNotEditing();
    void clearPresetLeavesNothingSelected();

    // ---- 标签回声回归：模拟 EditorDock::tagsEdited → MainWindow → syncFromTags ----
    void typingSurvivesTagEcho();
    void tagTableEditSyncsFieldValue();
    void switchingPresetSurvivesTagEcho();

private:
    void setGeom(int kind, bool area);
    const Catalog *m_catalog = nullptr;
    FakeTarget m_target;
    PresetBar *m_bar = nullptr;
    int m_kind = 1;
    bool m_area = false;
};

void TestPresetBar::init()
{
    m_catalog = &builtinCatalog();
    QVERIFY(!m_catalog->isEmpty());
    m_target = FakeTarget{};
    m_kind = 1;
    m_area = false;
    m_bar = new PresetBar(m_catalog);
    m_bar->setTarget(&m_target);
    // 复现 MainWindow 对 EditorDock::tagsEdited 的处理：程序写标签会回声一次
    m_target.m_echo = true;
    m_target.m_onChange = [this] {
        m_bar->syncFromTags(m_target.m_tags, m_kind, m_area);
    };
    m_bar->setEditingEnabled(true);
    m_bar->setFeatureLoaded(true);
    m_bar->show();
}

void TestPresetBar::cleanup()
{
    delete m_bar;
    m_bar = nullptr;
}

void TestPresetBar::setGeom(int kind, bool area)
{
    m_kind = kind;
    m_area = area;
    m_bar->setGeometry(kind, area);
}

void TestPresetBar::startsOnFallbackPreset()
{
    // 几何未定（还没开始画）时不预选地物。原来默认挂「一般线」，「新建地物」
    // 就永远按线走，面连入口都没有——就是「点新建地物只能画点或线」的根因。
    QVERIFY2(m_bar->presetId().isEmpty(), qPrintable(m_bar->presetId()));
    // 几何一旦定下来，兜底地物必须立刻补上，否则画完草稿属性栏还显示「无」。
    setGeom(1, false);
    QCOMPARE(m_bar->presetId(), QStringLiteral("generic-line"));
    setGeom(1, true);
    QCOMPARE(m_bar->presetId(), QStringLiteral("generic-area"));
    setGeom(0, false);
    QCOMPARE(m_bar->presetId(), QStringLiteral("generic-point"));
}

void TestPresetBar::silentSelectionDoesNotWriteTags()
{
    setGeom(1, true);
    m_bar->choosePreset(QStringLiteral("water"));
    // 选地物只是「记住下次用什么」，此刻没有草稿可写，绝不能凭空造标签
    QCOMPARE(m_bar->presetId(), QStringLiteral("water"));
    QVERIFY(m_target.m_tags.isEmpty());
}

void TestPresetBar::userSelectionWritesTags()
{
    setGeom(1, true);
    QSignalSpy chosen(m_bar, &PresetBar::presetChosen);
    m_bar->activatePreset(QStringLiteral("water"));

    QCOMPARE(chosen.count(), 1);
    QCOMPARE(chosen.first().first().toString(), QStringLiteral("water"));
    QCOMPARE(m_target.value("natural"), QStringLiteral("water"));
}

void TestPresetBar::switchingPresetReplacesFixedTags()
{
    setGeom(1, true);
    m_bar->activatePreset(QStringLiteral("water"));
    m_target.m_tags.append({QStringLiteral("name"), QStringLiteral("东湖")});

    m_bar->activatePreset(QStringLiteral("forest"));
    QCOMPARE(m_target.value("natural"), QString());
    QCOMPARE(m_target.value("landuse"), QStringLiteral("forest"));
    QCOMPARE(m_target.value("name"), QStringLiteral("东湖"));
}

void TestPresetBar::switchingPresetKeepsHandEditedTags()
{
    m_target.m_tags.append({QStringLiteral("building"), QStringLiteral("house")});
    m_bar->syncFromTags(m_target.m_tags, 1, true);
    QCOMPARE(m_bar->presetId(), QStringLiteral("building"));

    m_bar->activatePreset(QStringLiteral("forest"));
    QCOMPARE(m_target.value("building"), QStringLiteral("house"));
    QCOMPARE(m_target.value("landuse"), QStringLiteral("forest"));
    QVERIFY2(m_bar->statusText().contains(QStringLiteral("保留")),
             qPrintable(m_bar->statusText()));
}

void TestPresetBar::syncFromTagsIdentifiesPreset()
{
    const QVector<osm::Tag> tags{{QStringLiteral("natural"), QStringLiteral("water")},
                                 {QStringLiteral("name"), QStringLiteral("东湖")}};
    m_bar->syncFromTags(tags, 1, true);
    QCOMPARE(m_bar->presetId(), QStringLiteral("water"));

    auto *combo = m_bar->findChild<QComboBox *>(QStringLiteral("PresetCombo"));
    QVERIFY(combo != nullptr);
    QCOMPARE(combo->currentData().toString(), QStringLiteral("water"));
}

void TestPresetBar::geometryFiltersCandidates()
{
    auto *combo = m_bar->findChild<QComboBox *>(QStringLiteral("PresetCombo"));
    QVERIFY(combo != nullptr);

    setGeom(1, false); // 线
    QVERIFY2(combo->findData(QStringLiteral("river")) >= 0, "线工具里应该有河流");
    QCOMPARE(combo->findData(QStringLiteral("water")), -1);

    setGeom(1, true); // 面
    QVERIFY(combo->findData(QStringLiteral("water")) >= 0);
    QCOMPARE(combo->findData(QStringLiteral("river")), -1);

    setGeom(0, false); // 点
    QVERIFY(combo->findData(QStringLiteral("spring")) >= 0);
    QCOMPARE(combo->findData(QStringLiteral("building")), -1);
}

void TestPresetBar::requiredFieldShowsHint()
{
    setGeom(1, true);
    m_bar->activatePreset(QStringLiteral("school"));
    QVERIFY2(m_bar->statusText().contains(QStringLiteral("必填")),
             qPrintable(m_bar->statusText()));

    auto *name = m_bar->findChild<QLineEdit *>(QStringLiteral("PresetField_name"));
    QVERIFY(name != nullptr);
    QTest::keyClicks(name, QStringLiteral("first"));
    QVERIFY2(!m_bar->statusText().contains(QStringLiteral("必填")),
             qPrintable(m_bar->statusText()));
}

void TestPresetBar::textFieldWritesTag()
{
    setGeom(1, true);
    m_bar->activatePreset(QStringLiteral("water"));

    auto *name = m_bar->findChild<QLineEdit *>(QStringLiteral("PresetField_name"));
    QVERIFY(name != nullptr);
    QTest::keyClicks(name, QStringLiteral("east"));
    QCOMPARE(m_target.value("name"), QStringLiteral("east"));
}

void TestPresetBar::enumFieldWritesTag()
{
    setGeom(1, true);
    m_bar->activatePreset(QStringLiteral("water"));

    auto *kind = m_bar->findChild<QComboBox *>(QStringLiteral("PresetField_water"));
    QVERIFY(kind != nullptr);
    const int index = kind->findData(QStringLiteral("lake"));
    QVERIFY(index >= 0);
    kind->setCurrentIndex(index);
    QCOMPARE(m_target.value("water"), QStringLiteral("lake"));

    kind->setCurrentIndex(0); // 「（空）」= 删掉这个键
    QCOMPARE(m_target.value("water"), QString());
}

void TestPresetBar::checkFieldWritesAndClears()
{
    setGeom(1, false);
    m_bar->activatePreset(QStringLiteral("motorway"));
    QCOMPARE(m_target.value("oneway"), QStringLiteral("yes")); // default: yes

    auto *box = m_bar->findChild<QCheckBox *>(QStringLiteral("PresetField_oneway"));
    QVERIFY(box != nullptr);
    box->setChecked(false);
    QCOMPARE(m_target.value("oneway"), QString());
}

void TestPresetBar::newFeatureGetsDefaultValue()
{
    m_target.m_new = true;
    setGeom(1, false);
    m_bar->activatePreset(QStringLiteral("motorway"));
    QCOMPARE(m_target.value("oneway"), QStringLiteral("yes"));

    // 已有要素不套默认值：那等于凭空改数据
    FakeTarget existing;
    existing.m_new = false;
    PresetBar bar(m_catalog);
    bar.setTarget(&existing);
    bar.setGeometry(1, false);
    bar.setEditingEnabled(true);
    bar.setFeatureLoaded(true);
    bar.activatePreset(QStringLiteral("motorway"));
    QCOMPARE(existing.value("oneway"), QString());
}

void TestPresetBar::disabledWhenNotEditing()
{
    m_bar->setEditingEnabled(false);
    auto *combo = m_bar->findChild<QComboBox *>(QStringLiteral("PresetCombo"));
    auto *apply = m_bar->findChild<QToolButton *>(QStringLiteral("PresetApply"));
    QVERIFY(combo && apply);
    QVERIFY(!combo->isEnabled());
    QVERIFY(!apply->isEnabled());
}

void TestPresetBar::clearPresetLeavesNothingSelected()
{
    // 点画布空白 = 不打算改刚才那条要素。属性栏必须真的回到「无」：
    // 下拉留空、字段清掉，而且不能顺手改标签（清空不是一次编辑）。
    setGeom(1, true);
    m_bar->activatePreset(QStringLiteral("water"));
    m_target.m_tags.append({QStringLiteral("name"), QStringLiteral("东湖")});
    const auto before = m_target.m_tags;

    m_bar->clearPreset();
    QCOMPARE(m_bar->presetId(), QString());

    auto *combo = m_bar->findChild<QComboBox *>(QStringLiteral("PresetCombo"));
    QVERIFY(combo != nullptr);
    QCOMPARE(combo->currentIndex(), -1);
    QVERIFY2(combo->currentText().isEmpty(), qPrintable(combo->currentText()));
    QVERIFY(!m_bar->findChild<QLineEdit *>(QStringLiteral("PresetField_name")));
    QCOMPARE(m_target.m_tags.size(), before.size());

    // 清成「无」之后再选地物，一切照常
    m_bar->activatePreset(QStringLiteral("forest"));
    QCOMPARE(m_bar->presetId(), QStringLiteral("forest"));
    QCOMPARE(m_target.value("landuse"), QStringLiteral("forest"));
    QCOMPARE(m_target.value("name"), QStringLiteral("东湖"));
}

void TestPresetBar::typingSurvivesTagEcho()
{
    setGeom(1, true);
    m_bar->activatePreset(QStringLiteral("water"));
    auto *name = m_bar->findChild<QLineEdit *>(QStringLiteral("PresetField_name"));
    QVERIFY(name != nullptr);
    QPointer<QLineEdit> alive = name; // 控件被 delete 后会自动置空

    name->setFocus();
    QTest::keyClicks(name, QStringLiteral("EastLake"));
    QVERIFY2(!alive.isNull(), "字段打字触发的标签回声不能销毁正在编辑的控件");
    QCOMPARE(alive->text(), QStringLiteral("EastLake"));
    QCOMPARE(m_target.value("name"), QStringLiteral("EastLake"));
}

void TestPresetBar::tagTableEditSyncsFieldValue()
{
    setGeom(1, true);
    m_bar->activatePreset(QStringLiteral("water"));
    auto *name = m_bar->findChild<QLineEdit *>(QStringLiteral("PresetField_name"));
    QVERIFY(name != nullptr);
    QPointer<QLineEdit> alive = name;

    // 模拟用户在「原始标签」表里手工改了 name（不是属性栏自己写的），
    // 这时才允许同步：同一地物应增量回灌值，而不是重建控件。
    preset::setTagValue(m_target.m_tags, QStringLiteral("name"), QStringLiteral("EastLake"));
    m_bar->syncFromTags(m_target.m_tags, m_kind, m_area);

    QVERIFY2(!alive.isNull(), "同一地物的标签同步不该重建控件");
    QCOMPARE(alive->text(), QStringLiteral("EastLake"));
    QCOMPARE(m_bar->presetId(), QStringLiteral("water"));
}

void TestPresetBar::switchingPresetSurvivesTagEcho()
{
    // 用户把 building=yes 手工改成 house 后换地物：旧键会保留，回声里的
    // 反查不能把下拉认回「建筑」，也不能把「保留」提示清掉。
    preset::setTagValue(m_target.m_tags, QStringLiteral("building"), QStringLiteral("house"));
    m_bar->syncFromTags(m_target.m_tags, 1, true);
    m_kind = 1;
    m_area = true;
    QCOMPARE(m_bar->presetId(), QStringLiteral("building"));

    m_bar->activatePreset(QStringLiteral("forest"));
    QCOMPARE(m_bar->presetId(), QStringLiteral("forest"));
    QCOMPARE(m_target.value("building"), QStringLiteral("house"));
    QCOMPARE(m_target.value("landuse"), QStringLiteral("forest"));
    QVERIFY2(m_bar->statusText().contains(QStringLiteral("保留")),
             qPrintable(m_bar->statusText()));
}

QTEST_MAIN(TestPresetBar)
#include "tst_presetbar.moc"
