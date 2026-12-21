// ============================================================================
// app/ui/actionregistry.h —— 功能 id → 处理器 的进程内注册表
//
// 职责：保存"某个功能被触发时该执行什么"。目前唯一的写入方是插件
//       （PluginManager 加载时经 AppPluginHost 登记），读取方是
//       MainWindow::triggerFeature()。
// 为什么需要它：插件在 MainWindow 构造之前就完成注册——那时 FeatureCatalog
//       必须已经定稿（buildActions() 要按它建 QAction），窗口对象根本还不存在，
//       没有成员可写。
// 为什么内置处理器不搬进来：内置处理器的 lambda 捕获了 MainWindow*，生命周期
//       与窗口绑定；放进全局表后，若同时存在两个窗口（测试里会），后注册的会
//       覆盖前者的 this，触发旧窗口的菜单就会调到新窗口上。插件处理器不捕获
//       窗口，天然可以全局，因此两类处理器各走各的路由，由 triggerFeature()
//       先查窗口成员、再查本表。
// 为什么这里可以用单例：src/app 只编进 osm_workbench 一个可执行目标，不存在
//       core 里那种"库被多个模块各链接一份静态数据"的问题。这与
//       DataProviderRegistry::instance() 的性质不同，不要一概而论。
// ============================================================================

#pragma once

#include <QtCore/qhash.h>
#include <QtCore/qstring.h>

#include <functional>
#include <utility>

namespace app {

class ActionRegistry
{
    friend class PluginManager;
public:
    static ActionRegistry &instance()
    {
        static ActionRegistry registry;
        return registry;
    }

    /** id 为空或 handler 为空时忽略；重复注册覆盖旧项（插件重载场景）。 */
    void registerHandler(const QString &id, std::function<void()> handler)
    {
        if (id.isEmpty() || !handler)
            return;
        m_handlers.insert(id, std::move(handler));
        m_owners.insert(id, m_registeringFile);
    }

    bool hasHandler(const QString &id) const { return m_handlers.contains(id); }

    /** 未注册时返回空 function（调用前先用 hasHandler 或判空）。 */
    std::function<void()> handler(const QString &id) const { return m_handlers.value(id); }

    /** 仅供测试断言「注册确实生效」。 */
    int count() const { return m_handlers.size(); }

    QString ownerFile(const QString &id) const { return m_owners.value(id); }
    void removeHandler(const QString &id) { m_handlers.remove(id); m_owners.remove(id); }
    void clear() { m_handlers.clear(); m_owners.clear(); }

private:
    ActionRegistry() = default;
    QString m_registeringFile;
    QHash<QString, QString> m_owners;
    QHash<QString, std::function<void()>> m_handlers;
};

} // namespace app
