// ============================================================================
// core/plugin/buildkey.cpp —— BuildKey 的构造与比较
// 所属：src/core（osm_core 共享库）
//
// 作用：把编译期的工具链信息（Qt 版本、_MSC_VER、Debug/Release、工程版本）
//       收进一个可比较的值，供运行时校验插件 ABI。
// 思路：current() 全部由宏推导，不做任何 IO；析构/构造无副作用，插件可以在
//       metadata() 里安全调用。
// ============================================================================

#include "plugin/buildkey.h"

namespace core {
namespace plugin {

BuildKey BuildKey::current()
{
    BuildKey key;
#if defined(_MSC_VER)
    key.msvcVersion = static_cast<quint32>(_MSC_VER);
#endif
    // Qt 用 QT_DEBUG 标记自身构建；MSVC 的 _DEBUG 标记运行库。两者任一为真都
    // 说明这是 Debug 配置——这正是会与 Release 插件互相踩内存的情形。
#if defined(QT_DEBUG) || defined(_DEBUG)
    key.debugBuild = true;
#endif
    key.projectVersion = OSM_WB_VERSION_NUMBER;
    return key;
}

bool BuildKey::operator==(const BuildKey &other) const
{
    return qtVersion == other.qtVersion
        && msvcVersion == other.msvcVersion
        && debugBuild == other.debugBuild
        && projectVersion == other.projectVersion;
}

QString BuildKey::toString() const
{
    const quint32 major = (qtVersion >> 16) & 0xFFu;
    const quint32 minor = (qtVersion >> 8) & 0xFFu;
    const quint32 patch = qtVersion & 0xFFu;
    const QString msvc = msvcVersion == 0 ? QStringLiteral("非MSVC")
                                          : QString::number(msvcVersion);
    return QStringLiteral("Qt %1.%2.%3 / MSVC %4 / %5 / 工程 %6")
        .arg(major).arg(minor).arg(patch)
        .arg(msvc)
        .arg(debugBuild ? QStringLiteral("Debug") : QStringLiteral("Release"))
        .arg(projectVersion);
}

} // namespace plugin
} // namespace core
