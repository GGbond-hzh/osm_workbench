// ============================================================================
// core/plugin/buildkey.h —— 主程序与插件的构建标识
//
// 职责：用四个字段描述"这份二进制是用什么工具链、什么配置编出来的"，供
//       PluginManager 在加载前逐字段比对。不一致就拒绝加载。
// 为什么需要它：QPluginLoader 只校验 Qt 版本与 IID，**不校验** MSVC 工具链、
//       /MD 与 /MDd、C++ 标准库版本、主程序版本。Debug 主程序加载 Release
//       插件不会报错，而是在某个随机时刻崩溃——比直接拒绝加载难查得多。
// 用法：
//   core::plugin::BuildKey key = core::plugin::BuildKey::current();
//   if (pluginKey != hostKey) { /* 记日志，跳过 */ }
// ============================================================================

#pragma once

#include "osmcore_export.h"

#include <QtCore/qglobal.h>
#include <QtCore/qstring.h>

// 主程序版本号（major*10000 + minor*100 + patch），由 CMake 注入。
// 独立编译插件（不经过本工程 CMake）时缺这个宏，退化为 0 让对方明确拒绝。
#ifndef OSM_WB_VERSION_NUMBER
#  define OSM_WB_VERSION_NUMBER 0
#endif

namespace core {
namespace plugin {

struct OSM_CORE_EXPORT BuildKey
{
    quint32 qtVersion = QT_VERSION;   ///< 形如 0x060A01（Qt 6.10.1）
    quint32 msvcVersion = 0;          ///< _MSC_VER；非 MSVC 工具链为 0
    bool debugBuild = false;          ///< /MDd 与 /MD 混用必崩，单独比一位
    quint32 projectVersion = 0;       ///< OSM_WB_VERSION_NUMBER

    /** 当前进程/当前模块所属的构建标识。 */
    static BuildKey current();

    bool operator==(const BuildKey &other) const;
    bool operator!=(const BuildKey &other) const { return !(*this == other); }

    /** 给人看的一行，用于日志与「插件信息」对话框。 */
    QString toString() const;
};

} // namespace plugin
} // namespace core
