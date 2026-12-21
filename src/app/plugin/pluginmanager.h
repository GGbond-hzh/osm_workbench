// ============================================================================
// app/plugin/pluginmanager.h —— 插件发现、校验与加载
// 所属：src/app（osm_workbench 可执行目标）
//
// 职责：扫描插件目录，逐个用 QPluginLoader 打开，校验接口与 BuildKey，
//       调用 IPlugin::initialize() 让插件把能力注册进宿主。
// 设计要点：
//   · **永不卸载**。QPluginLoader 与它加载的 DLL 一直活到进程退出：插件注册的
//     std::function 与 QObject 都指向 DLL 里的代码，unload 之后就是悬垂指针。
//     即使 initialize() 失败也不卸载——它可能已经注册了一半东西。
//   · 失败隔离。每个插件单独 try/catch，任何一个失败都不影响其它插件与主程序
//     启动；失败原因逐条记进 Entry::message，供「帮助 → 插件信息」展示。
//   · 加载顺序按文件名字典序，保证可复现（插件之间不应有顺序依赖，但出问题时
//     至少要能重现同样的顺序）。
// ============================================================================

#pragma once

#include "plugin/buildkey.h"

#include <QtCore/qobject.h>
#include <QtCore/qset.h>
#include <QtCore/qstring.h>
#include <QtCore/qstringlist.h>
#include <QtCore/qvector.h>

#include <memory>
#include <QPointer>
#include <vector>

QT_BEGIN_NAMESPACE
class QPluginLoader;
QT_END_NAMESPACE

namespace core {
namespace plugin {
class Host;
}
}

namespace app {

class PluginManager
{
public:
    enum class Status {
        Loaded,       ///< 已加载并初始化成功
        NotAPlugin,   ///< 是 DLL，但没有实现 core::plugin::IPlugin
        AbiMismatch,  ///< BuildKey 与主程序不一致（工具链/配置/版本不同）
        InitFailed,   ///< initialize() 返回 false 或抛异常
        LoadFailed,   ///< 依赖缺失、文件损坏、不是有效 DLL
        Disabled,     ///< 用户在图管理器里禁用了它（文件仍在）
    };

    struct Entry
    {
        QString file;   ///< 绝对路径
        QString id;     ///< metadata().id；读不到时为空
        QString name;   ///< metadata().name
        QString version;///< 插件自身版本
        QString vendor; ///< 提供者
        Status status = Status::NotAPlugin;
        QString message;///< 失败原因或成功提示
        core::plugin::BuildKey buildKey;
        QPointer<QObject> instance;
    };

    static PluginManager &instance();

    /** 独立实例。生产代码用 instance()；测试用它来避免单例的去重状态
     *  （同一个 DLL 需要被"重新发现"以验证 ABI 拒绝等场景）。 */
    PluginManager() = default;
    PluginManager(const PluginManager &) = delete;
    PluginManager &operator=(const PluginManager &) = delete;

    /** 默认搜索路径：<exe目录>/plugins，以及环境变量 OSM_WB_PLUGIN_PATH
     *  （分号分隔，可多个）。测试与开发用后者，避免往源码树里拷 DLL。 */
    QStringList searchPaths() const;

    /** 加载单个目录下全部 *.dll；返回成功加载的数量。可重复调用（内部去重）。 */
    int loadAll(const QString &directory, core::plugin::Host *host);

    /** 遍历 searchPaths() 逐个加载。 */
    int loadAll(core::plugin::Host *host);

    const QVector<Entry> &entries() const { return m_entries; }
    int loadedCount() const;

    static QString statusText(Status status);

    /** 用户在插件管理器里取消勾选的插件 id。必须在 loadAll() 之前设置。 */
    void setDisabledIds(const QSet<QString> &ids) { m_disabled = ids; }
    const QSet<QString> &disabledIds() const { return m_disabled; }

    /** 插件目录：<exe目录>/plugins。管理器用它做"从 ZIP 安装"和"打开目录"。 */
    static QString pluginsDirectory();

    /**
     * 删除上一轮标记为"卸载"的插件文件。
     *
     * 为什么不在点卸载时立即删：DLL 已加载，文件被占用。管理器把路径写进
     * QSettings（plugins/pendingRemove），下次启动、加载之前才真正删除。
     * 必须在 loadAll() 之前调用。
     */
    static void applyPendingRemovals();

    ~PluginManager();

private:
    /** 保活：析构会卸载 DLL，因此只能在进程退出时统一释放。
     *  用 std::vector 而不是 QVector：QVector 要求元素可拷贝，
     *  unique_ptr 只能移动。 */
    std::vector<std::unique_ptr<QPluginLoader>> m_loaders;
    QVector<Entry> m_entries;
    QSet<QString> m_visited;   ///< 已处理过的规范化路径，避免重复加载
    QSet<QString> m_disabled;  ///< 用户禁用的插件 id
};

} // namespace app
