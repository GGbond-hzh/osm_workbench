// ============================================================================
// tst_featurecatalog.cpp —— 功能目录的运行期追加与冻结
//
// 覆盖：
//   · registerFeature 追加成功，find() 能取到，all() 条目数 +1
//   · 重复 id / menuPath 不含 '/' / 空 id 一律拒绝，且不污染目录
//   · freeze() 之后拒绝一切追加（保护 find() 返回的指针不因重分配失效）
// 注意：freeze 是进程级状态，冻结用例放在最后执行（Qt Test 按声明顺序跑）。
// ============================================================================

#include "ui/featurecatalog.h"

#include <QtTest>

using namespace app;

namespace {

FeatureSpec pluginSpec(const QString &id, const QString &menuPath)
{
    FeatureSpec spec;
    spec.id = id;
    spec.title = QStringLiteral("插件测试项");
    spec.menuPath = menuPath;
    spec.status = FeatureStatus::Implemented;
    spec.job = FeatureJob::None;
    spec.summary = QStringLiteral("由测试注册的功能项");
    spec.order = 100;
    return spec;
}

} // namespace

class TestFeatureCatalog : public QObject
{
    Q_OBJECT

private slots:
    void builtinTableIsNotEmpty();
    void registerAppendsAndIsFindable();
    void rejectsDuplicateId();
    void rejectsMenuPathWithoutSlash();
    void rejectsEmptyId();
    void freezeStopsFurtherRegistration();
};

void TestFeatureCatalog::builtinTableIsNotEmpty()
{
    QVERIFY(!FeatureCatalog::all().isEmpty());
    QVERIFY(!FeatureCatalog::frozen());
}

void TestFeatureCatalog::registerAppendsAndIsFindable()
{
    const int before = FeatureCatalog::all().size();
    const FeatureSpec spec = pluginSpec(QStringLiteral("plugin.test.one"),
                                        QStringLiteral("插件/测试"));

    QVERIFY(FeatureCatalog::registerFeature(spec));
    QCOMPARE(FeatureCatalog::all().size(), before + 1);

    const FeatureSpec *found = FeatureCatalog::find(QStringLiteral("plugin.test.one"));
    QVERIFY(found);
    QCOMPARE(found->title, QStringLiteral("插件测试项"));
    QCOMPARE(found->menuPath, QStringLiteral("插件/测试"));
    QCOMPARE(found->status, FeatureStatus::Implemented);
}

void TestFeatureCatalog::rejectsDuplicateId()
{
    const int before = FeatureCatalog::all().size();
    // 与内置条目冲突：必须保留内置项而不是覆盖
    const bool ok = FeatureCatalog::registerFeature(
        pluginSpec(QStringLiteral("file.open"), QStringLiteral("插件/测试")));
    QVERIFY(!ok);
    QCOMPARE(FeatureCatalog::all().size(), before);

    const FeatureSpec *builtin = FeatureCatalog::find(QStringLiteral("file.open"));
    QVERIFY(builtin);
    QVERIFY(builtin->menuPath != QStringLiteral("插件/测试"));
}

void TestFeatureCatalog::rejectsMenuPathWithoutSlash()
{
    const int before = FeatureCatalog::all().size();
    const bool ok = FeatureCatalog::registerFeature(
        pluginSpec(QStringLiteral("plugin.test.noslash"), QStringLiteral("没有斜杠")));
    QVERIFY(!ok);
    QCOMPARE(FeatureCatalog::all().size(), before);
    QVERIFY(!FeatureCatalog::find(QStringLiteral("plugin.test.noslash")));
}

void TestFeatureCatalog::rejectsEmptyId()
{
    const int before = FeatureCatalog::all().size();
    QVERIFY(!FeatureCatalog::registerFeature(
        pluginSpec(QString(), QStringLiteral("插件/测试"))));
    QCOMPARE(FeatureCatalog::all().size(), before);
}

void TestFeatureCatalog::freezeStopsFurtherRegistration()
{
    FeatureCatalog::freeze();
    QVERIFY(FeatureCatalog::frozen());

    const int before = FeatureCatalog::all().size();
    QVERIFY(!FeatureCatalog::registerFeature(
        pluginSpec(QStringLiteral("plugin.test.afterfreeze"), QStringLiteral("插件/测试"))));
    QCOMPARE(FeatureCatalog::all().size(), before);

    // 冻结是幂等的，重复调用不改变状态
    FeatureCatalog::freeze();
    QVERIFY(FeatureCatalog::frozen());
}

// 必须用 QTEST_MAIN（QGuiApplication）而不是 QTEST_APPLESS_MAIN：
// FeatureSpec 里的 QKeySequence 构造会访问平台集成层，没有应用实例会直接崩
// （访问违例在 QKeySequence::QKeySequence）。测试因此以 -platform offscreen 注册。
QTEST_MAIN(TestFeatureCatalog)
#include "tst_featurecatalog.moc"
