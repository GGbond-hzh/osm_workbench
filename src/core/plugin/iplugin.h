// ============================================================================
// core/plugin/iplugin.h —— 插件与主程序之间唯一的 ABI 契约
//
// 职责：定义一个 QObject 插件类的三个方法。主程序只认这个接口，不认插件的
//       具体类型；插件也只需要 include 本文件与 host.h 就能工作。
// IID 约定：org.osmworkbench.core.IPlugin/<major>。改动接口语义时递增 major，
//       让旧插件被 QPluginLoader 直接判定为"不是本程序的插件"而不是加载后崩。
// 版本纪律：接口一旦发布就只能加纯虚函数以外的内容（默认实现或新接口）；
//       加纯虚函数等于破坏 ABI，必须递增 IID 并同步升级插件。
// ============================================================================

#pragma once

#include "plugin/host.h"
#include "plugin/pluginmetadata.h"

#include <QtCore/qobject.h>

namespace core {
namespace plugin {

class IPlugin
{
public:
    virtual ~IPlugin() = default;

    /** 身份信息与构建标识。可能在 initialize() 之前被调用。 */
    virtual PluginMetadata metadata() const = 0;

    /**
     * 初始化：注册 Provider、注册功能项。
     * @return false 表示本插件不可用；主程序会记录原因并继续加载其它插件。
     *         失败不是致命错误——插件坏掉不该拖垮整个程序。
     */
    virtual bool initialize(Host *host, QString *error) = 0;

    /** 进程退出前的清理。实现应保证可重入、不抛异常。 */
    virtual void shutdown() = 0;
};

} // namespace plugin
} // namespace core

Q_DECLARE_INTERFACE(core::plugin::IPlugin, "org.osmworkbench.core.IPlugin/1")
