// ============================================================================
// fileassociation.h —— 把 .osmwp 关联到本程序（双击工程文件即打开）
// 所属：src/app（osm_workbench 可执行目标）
//
// 作用：读写「当前用户」级的文件关联，使资源管理器里的 .osmwp 双击能直接
//       启动本程序并带上文件路径（程序侧由 main.cpp 的位置参数接收）。
// 思路：
//   · 只写 HKEY_CURRENT_USER\Software\Classes，不需要管理员权限，也不影响
//     其他用户；卸载/换目录后可以再用同一入口覆盖。
//   · 关联不是偷偷做的：必须由用户从菜单点「注册 .osmwp 文件关联…」才会写
//     注册表。程序不会在启动或保存时自行改系统设置。
//   · 判定是否已关联 = 注册表里的命令行是否指向 *当前这个 exe*。把程序挪到
//     别处后就会判为未关联，提示重新注册，而不是让双击指向一个不存在的路径。
//   · 非 Windows 平台这些函数返回 false（本项目目标平台为 Windows 桌面）。
// 调用：MainWindow::actRegisterProjectAssociation()；main.cpp 无需感知。
// ============================================================================

#pragma once

#include <QString>

namespace app {

/** ProgID：注册表里代表「OSM Workbench 工程文件」这个类型的标识。 */
QString projectProgId();

/** 当前 exe 对应的 open 命令，形如 "D:\...\osm_workbench.exe" "%1"。 */
QString projectOpenCommand();

/** 是否已把 .osmwp 关联到当前可执行文件。 */
bool isProjectAssociationRegistered();

/**
 * 注册（或更新）关联：写 ProgID、扩展名、图标、打开命令，并通知外壳刷新。
 * @param error 失败原因（可直接展示）
 */
bool registerProjectAssociation(QString *error = nullptr);

/** 撤销关联（只删属于本程序的 ProgID 与扩展名指向）。 */
bool unregisterProjectAssociation(QString *error = nullptr);

} // namespace app
