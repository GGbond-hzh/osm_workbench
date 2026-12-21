// ============================================================================
// app/plugin/apppluginhost.h —— 宿主能力的实现（core::plugin::Host）
// 所属：src/app（osm_workbench 可执行目标）
//
// 职责：把插件提出的两类请求落到具体位置：
//   · providers()          → AppController 持有的 DataProviderRegistry
//   · registerFeature()    → FeatureCatalog（菜单/工具栏数据源）+ ActionRegistry（处理器）
// 为什么在 app 层：core 里的 Host 只是接口，注册目标（FeatureCatalog、ActionRegistry）
//       都属于界面层，core 不该知道它们的存在。插件只依赖 core 的头文件，
//       实现细节留在这里。
// ============================================================================

#pragma once

#include "plugin/host.h"
#include "plugin/selectionhost.h"
#include "plugin/dockhost.h"

#include <QtCore/qstringlist.h>

namespace core {
class DataProviderRegistry;
}

class AppController;   // 全局命名空间（appcontroller.h 没有 namespace app）

namespace app {

class AppPluginHost : public core::plugin::Host, public core::plugin::SelectionHost,
                      public core::plugin::DockHost
{
public:
    AppPluginHost(core::DataProviderRegistry *providers, ::AppController *controller);
    using Snapshot = core::plugin::SelectionSnapshot;
    std::function<Snapshot()> selectionReader;
    Snapshot currentSelection() const override
    { return selectionReader ? selectionReader() : Snapshot{}; }

    core::DataProviderRegistry &providers() override;
    bool registerFeature(const core::plugin::FeatureContribution &spec,
                         std::function<void()> handler,
                         QString *error) override;
    void log(const QString &message) override;
    void warn(const QString &message) override;
    core::plugin::BuildKey buildKey() const override;

    // v2：把工作区图层告诉插件、把插件的成果接进画布
    QVector<core::plugin::LayerSummary> layers() const override;
    bool addLayerFromProvider(std::unique_ptr<core::DataProvider> provider,
                              const QString &displayName, QString *error) override;

    // v3：让插件读到数据库图层的要素（图层没有本地文件时唯一的通路）
    std::unique_ptr<core::DataProvider> openLayer(const QString &layerId,
                                                  QString *error) override;

    /** 加载过程中产生的警告（快捷键无法解析、功能 id 冲突等），供界面展示。 */
    const QStringList &warnings() const { return m_warnings; }

private:
    core::DataProviderRegistry *m_providers = nullptr;
    ::AppController *m_controller = nullptr;
    QStringList m_warnings;
};

} // namespace app
