// ============================================================================
// tst_pluginhost.cpp —— 插件加载链路的端到端测试
//
// 覆盖：
//   · 从真实目录加载插件 DLL，状态为「已加载」
//   · 插件注册的 Provider 进入【宿主】的注册表，并且能被 createProvider 创建
//     （这一条是"插件注册真的生效"唯一的机器证据：如果插件写进了自己那份
//     副本，这里会拿到 nullptr）
//   · 插件注册的功能项被宿主收到
//   · BuildKey 不一致时拒绝加载，且不影响宿主
//
// 插件源码不在本仓库（见 README「插件」），因此目录由环境变量
// OSM_WB_TEST_PLUGIN_DIR 传入；未设置时整组用例 QSKIP，不制造假绿。
// ============================================================================

#include "io/provider/DataProvider.h"
#include "io/provider/DataProviderRegistry.h"
#include "plugin/buildkey.h"
#include "plugin/host.h"
#include "plugin/selectionhost.h"
#include "plugin/dockhost.h"
#include "plugin/pluginmanager.h"

#include <QtTest>

namespace {

/** 最小宿主：把注册结果收进内存，供断言检查。 */
class StubHost : public core::plugin::Host, public core::plugin::SelectionHost,
                 public core::plugin::DockHost
{
public:
    explicit StubHost(core::plugin::BuildKey key = core::plugin::BuildKey::current())
        : m_key(key)
    {
        m_registry.registerBuiltinProviders();
    }

    core::DataProviderRegistry &providers() override { return m_registry; }
    core::plugin::SelectionSnapshot currentSelection() const override { return {}; }

    bool registerFeature(const core::plugin::FeatureContribution &spec,
                         std::function<void()> handler,
                         QString *error) override
    {
        if (!handler) {
            if (error)
                *error = QStringLiteral("没有处理器");
            return false;
        }
        m_features.append(spec);
        return true;
    }

    void log(const QString &message) override { m_logs.append(message); }
    void warn(const QString &message) override { m_logs.append(message); }
    core::plugin::BuildKey buildKey() const override { return m_key; }

    // v2 能力：测试宿主不落图层，只证明接口可被实现
    QVector<core::plugin::LayerSummary> layers() const override { return {}; }
    bool addLayerFromProvider(std::unique_ptr<core::DataProvider>, const QString &,
                              QString *error) override
    {
        if (error)
            *error = QStringLiteral("测试宿主不支持添加图层");
        return false;
    }

    core::DataProviderRegistry m_registry;
    QVector<core::plugin::FeatureContribution> m_features;
    QStringList m_logs;

private:
    core::plugin::BuildKey m_key;
};

} // namespace

class TestPluginHost : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase();
    void loadsPluginAndRegistersProvider();
    void rejectsAbiMismatch();

private:
    QString mPluginDir;
};

void TestPluginHost::initTestCase()
{
    mPluginDir = qEnvironmentVariable("OSM_WB_TEST_PLUGIN_DIR");
    if (mPluginDir.isEmpty())
        QSKIP("未设置 OSM_WB_TEST_PLUGIN_DIR（插件源码独立于本仓库，见 README）");
    if (!QDir(mPluginDir).exists())
        QSKIP(qPrintable(QStringLiteral("插件目录不存在: %1").arg(mPluginDir)));
}

void TestPluginHost::loadsPluginAndRegistersProvider()
{
    StubHost host;
    app::PluginManager manager;

    // 插件目录里可能不止一个插件（示例插件与真实插件并存），所以这里不能断言
    // "总数恰好为 1"——那会把测试绑死在某台机器的目录内容上。改为按 id 找目标插件。
    const int loaded = manager.loadAll(mPluginDir, &host);
    QVERIFY(loaded >= 1);
    if (QDir(mPluginDir).exists("loomscape.dll")) {
        bool registered = false;
        for (const auto &feature : host.m_features)
            if (feature.id == "org.osmworkbench.loomscape.bind") registered = true;
        QVERIFY2(registered, "Loomscape did not register its selection command");
        QVERIFY(!host.docks.isEmpty());
        QVERIFY(host.docks.first().create);
        QVERIFY(host.docks.first().refreshSelection);
    }

    const app::PluginManager::Entry *entry = nullptr;
    for (const auto &candidate : manager.entries()) {
        if (candidate.id == QStringLiteral("org.example.demo")) {
            entry = &candidate;
            break;
        }
    }
    QVERIFY2(entry != nullptr, "插件目录里没有 org.example.demo（示例插件未构建或未放到该目录）");
    QCOMPARE(entry->status, app::PluginManager::Status::Loaded);

    // ---- 关键断言：插件注册的 scheme 出现在【宿主】的注册表里 ----
    QVERIFY2(host.m_registry.contains(QStringLiteral("demo")),
             "插件注册的 demo: 没有进入宿主注册表——多半是各持一份静态数据（静态库时代的老坑）");

    QString error;
    const auto provider = host.m_registry.createProvider(QStringLiteral("demo:"), &error);
    QVERIFY2(provider != nullptr, qPrintable(error));
    QVERIFY(provider->isValid());

    // 功能项也要能收到（同样按 id 找，不假设只有一条）
    const core::plugin::FeatureContribution *greet = nullptr;
    for (const auto &feature : host.m_features) {
        if (feature.id == QStringLiteral("org.example.demo.hello")) {
            greet = &feature;
            break;
        }
    }
    QVERIFY2(greet != nullptr, "示例插件的命令没有注册到宿主");
    QCOMPARE(greet->menuPath, QStringLiteral("插件/示例插件"));
}

void TestPluginHost::rejectsAbiMismatch()
{
    // 伪造一个 debugBuild 相反的主程序标识：真实世界里对应"Debug 主程序装
    // Release 插件"，那是会随机崩内存的组合，必须在这一步就拒绝。
    core::plugin::BuildKey foreign = core::plugin::BuildKey::current();
    foreign.debugBuild = !foreign.debugBuild;

    StubHost host(foreign);
    app::PluginManager manager;

    QCOMPARE(manager.loadAll(mPluginDir, &host), 0);
    QVERIFY(!manager.entries().isEmpty());
    // 目录里每个插件都应被拒绝——不是"至少有一个被拒绝"
    for (const auto &entry : manager.entries())
        QCOMPARE(entry.status, app::PluginManager::Status::AbiMismatch);
    QVERIFY(!host.m_registry.contains(QStringLiteral("demo")));
    QVERIFY(host.m_features.isEmpty());
}

QTEST_APPLESS_MAIN(TestPluginHost)
#include "tst_pluginhost.moc"
