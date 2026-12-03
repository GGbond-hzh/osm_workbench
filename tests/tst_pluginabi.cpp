// ============================================================================
// tst_pluginabi.cpp —— 插件 ABI 契约的基本约束
//
// 覆盖：
//   · BuildKey 四字段的比较语义（同构相等、任一字段不同即不等）
//   · toString() 可读且包含 Qt 版本
//   · 工程版本号由 CMake 注入（OSM_WB_VERSION_NUMBER 非 0）
//   · IPlugin 能在只依赖 QtCore 的情况下被实现（编译期即验证接口无 GUI 依赖）
// ============================================================================

#include "plugin/buildkey.h"
#include "plugin/iplugin.h"

#include <QtTest>

using namespace core::plugin;

namespace {

/** 最小插件：只为验证接口可被实现、不需要任何 GUI 类型。 */
class StubPlugin : public IPlugin
{
public:
    PluginMetadata metadata() const override
    {
        PluginMetadata m;
        m.id = QStringLiteral("org.example.stub");
        m.name = QStringLiteral("桩插件");
        m.buildKey = BuildKey::current();
        return m;
    }
    bool initialize(Host *, QString *error) override
    {
        if (error)
            error->clear();
        return true;
    }
    void shutdown() override {}
};

} // namespace

class TestPluginAbi : public QObject
{
    Q_OBJECT

private slots:
    void currentIsStable();
    void comparesEveryField();
    void toStringIsReadable();
    void projectVersionInjected();
    void stubPluginSatisfiesInterface();
};

void TestPluginAbi::currentIsStable()
{
    const BuildKey a = BuildKey::current();
    const BuildKey b = BuildKey::current();
    QVERIFY(a == b);
    QVERIFY(!(a != b));
}

void TestPluginAbi::comparesEveryField()
{
    const BuildKey base = BuildKey::current();

    BuildKey other = base;
    other.qtVersion = base.qtVersion + 1;
    QVERIFY(other != base);

    other = base;
    other.msvcVersion = base.msvcVersion + 1;
    QVERIFY(other != base);

    other = base;
    other.debugBuild = !base.debugBuild;
    QVERIFY(other != base);

    other = base;
    other.projectVersion = base.projectVersion + 1;
    QVERIFY(other != base);
}

void TestPluginAbi::toStringIsReadable()
{
    const QString text = BuildKey::current().toString();
    QVERIFY(!text.isEmpty());
    QVERIFY2(text.contains(QStringLiteral("Qt ")), qPrintable(text));
    QVERIFY2(text.contains(QStringLiteral("工程")), qPrintable(text));
}

void TestPluginAbi::projectVersionInjected()
{
    // CMake 按 major*10000 + minor*100 + patch 注入；0 表示宏没传进来，
    // 那会让所有插件的 BuildKey 校验形同虚设。
    QVERIFY(BuildKey::current().projectVersion > 0);
}

void TestPluginAbi::stubPluginSatisfiesInterface()
{
    StubPlugin plugin;
    const PluginMetadata meta = plugin.metadata();
    QCOMPARE(meta.id, QStringLiteral("org.example.stub"));
    QVERIFY(meta.buildKey == BuildKey::current());

    QString error;
    QVERIFY(plugin.initialize(nullptr, &error));
    QVERIFY(error.isEmpty());

    // IID 必须与头文件里的声明一致；改这里等于改 ABI，需要同步递增版本
    QCOMPARE(QString::fromLatin1(qobject_interface_iid<IPlugin *>()),
             QStringLiteral("org.osmworkbench.core.IPlugin/1"));
}

QTEST_APPLESS_MAIN(TestPluginAbi)
#include "tst_pluginabi.moc"
