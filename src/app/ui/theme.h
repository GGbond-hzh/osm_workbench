// ============================================================================
// theme.h —— 语义色板定义
// 所属：src/app/ui（osm_workbench 可执行目标）
//
// 作用：定义 ThemeMode（深色/浅色）与 Theme（一组语义颜色），把原本散落在
//       QML Main.qml:42-60 的 19 个 color 属性搬进 C++，供 QPalette、QSS 与
//       各停靠面板/自绘控件统一取值。
// 思路：Theme 只是纯数据（不含 QObject），由 ThemeManager 单例持有并通过
//       QApplication::setPalette 广播；控件一律通过 ThemeManager 取色，
//       禁止在控件内部写死颜色，否则主题切换会漏掉该控件。
// 调用：ThemeManager::theme() 返回当前主题；Theme::forMode() 构造色板。
// ============================================================================

#pragma once

#include <QColor>
#include <QString>

namespace app {

// 主题模式：与「视图 → 主题」菜单的三项一一对应。
// System 表示跟随操作系统深色/浅色设置，由 ThemeManager 解析成实际色板。
enum class ThemeMode {
    Dark,
    Light,
    System,
};

// 语义色板。命名沿用原 QML：bg* 为背景层级（0 最深/最外，4 最亮），
// line* 为描边，text* 为文字层级（0 最强调，3 最弱），其余为强调色。
struct Theme {
    QColor bg0; // 窗口最外层/画布底色
    QColor bg1; // 面板内容背景
    QColor bg2; // 控件底色（输入框、菜单、工具栏）
    QColor bg3; // 次级控件底（表头、组框标题、按钮）
    QColor bg4; // 悬停/高亮底
    QColor line;     // 分割线、边框
    QColor lineSoft; // 更弱的内部网格线
    QColor text0;    // 主文字
    QColor text1;    // 次文字
    QColor text2;    // 弱文字（标签、表头）
    QColor text3;    // 最弱文字（占位、禁用）
    QColor accent;     // 主强调色（钴蓝 #1A5EFF，取自软件 logo）
    QColor accentSoft; // 主强调色的淡背景
    QColor blue;
    QColor blueSoft;
    QColor green;
    QColor greenSoft;
    QColor yellow;
    QColor red;
    QColor purple;
    QColor cyan;

    // 按模式构造色板
    static Theme forMode(ThemeMode mode);
};

// 主题模式的字符串互转：用于 QSettings 持久化
QString themeModeToString(ThemeMode mode);
ThemeMode themeModeFromString(const QString &value, ThemeMode fallback = ThemeMode::Light);

} // namespace app
