#include "plugin/iplugin.h"
#include "plugin/mcptools.h"

using namespace core::plugin;

class McpFixture final : public QObject, public IPlugin, public McpToolsV1 {
    Q_OBJECT
    Q_PLUGIN_METADATA(IID "org.osmworkbench.core.IPlugin/1")
    Q_INTERFACES(core::plugin::IPlugin)
    int count = 0;
public:
    PluginMetadata metadata() const override {
        return {"test.counter","Counter","1","Tests","Integration fixture",BuildKey::current()};
    }
    bool initialize(Host *host, QString *error) override {
        FeatureContribution action;
        action.id="test.counter.increment";
        action.title="Increment";
        action.menuPath="Plugins/Test";
        return host->registerFeature(action,[this]{ ++count; },error);
    }
    void shutdown() override {}
    QList<McpToolV1> mcpTools() const override {
        return {{"check","Check","Check counter",{{"expected","integer"}},{{"equal","boolean"}}}};
    }
    QString callMcp(const QString &name,const QJsonObject &args,QJsonObject &out) override {
        if (name!="check") return "Unknown method";
        out={{"equal",count==args["expected"].toInt()}};
        return {};
    }
};

#include "mcp_fixture.moc"
