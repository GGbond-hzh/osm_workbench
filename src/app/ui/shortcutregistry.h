// ============================================================================
// shortcutregistry.h —— 快捷键清单（功能目录 + 画布手势）
// 所属：src/app/ui（osm_workbench 可执行目标）
//
// 作用：把 FeatureCatalog 中带快捷键的条目整理成按类别分组的清单，并补充
//       滚轮、中键、Esc 等不在 QAction 里的画布手势；同时提供重复快捷键检查。
// 思路：快捷键仍然只定义在功能目录里，本模块只做“读取 + 分组 + 校验”，
//       不复制第二份 QKeySequence 表。快捷键一览对话框与启动期检查共用。
// 调用：ShortcutsDialog、MainWindow 启动检查、tst_userexperience。
// ============================================================================

#pragma once

#include <QString>
#include <QStringList>
#include <QVector>

namespace app {

struct ShortcutEntry
{
    QString id;      // 功能 id；手势为空
    QString group;   // 文件 / 编辑 / 视图与地图 / 工具 / 帮助 / 画布手势
    QString action;  // 功能名或手势名
    QString keys;    // 显示用快捷键文本
    QString note;    // 一句话说明
    bool available = true; // false = 功能仍在路线图中
};

// 全部快捷键条目，按对话框分组顺序排列
QVector<ShortcutEntry> shortcutEntries();

// 功能目录内部重复的快捷键；返回 "Ctrl+E：id1、id2" 形式，空 = 无冲突
QStringList duplicateCatalogShortcuts();

} // namespace app
