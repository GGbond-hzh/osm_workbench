// ============================================================================
// core/plugin/pluginmetadata.h —— 插件的自描述信息
//
// 职责：插件在 initialize() 之前就能被读到的身份信息。PluginManager 拿它做
//       三件事：打印/展示、ABI 校验（buildKey）、去重（id）。
// 注意：这是纯数据结构，全部成员 inline，不产生跨模块符号，因此不需要
//       OSM_CORE_EXPORT。若将来给它加了带 .cpp 实现的成员函数，记得补宏。
// ============================================================================

#pragma once

#include "plugin/buildkey.h"

#include <QtCore/qstring.h>

namespace core {
namespace plugin {

struct PluginMetadata
{
    QString id;          ///< 全局唯一，建议反向域名，如 "org.example.stats"
    QString name;        ///< 显示名
    QString version;     ///< 插件自身的版本，与 BuildKey 无关
    QString vendor;      ///< 作者/组织
    QString description; ///< 一句话说明，展示在「插件信息」里
    BuildKey buildKey;   ///< 编译该插件时所用的工具链
};

} // namespace plugin
} // namespace core
