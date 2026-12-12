// ============================================================================
// theme.cpp —— 深浅两套色板的具体取值
// 所属：src/app/ui（osm_workbench 可执行目标）
//
// 作用：实现 Theme::forMode() 与主题模式的字符串互转。
// 思路：以软件 logo 的钴蓝（#1A5EFF）+ 白色为主色，浅色主题是白底/浅蓝灰
//       分隔，深色主题用 logo 上的深海军蓝做底；两套语义角色一一对应。
// 调用：ThemeManager::setMode() 内部调用 forMode()。
// ============================================================================

#include "theme.h"

namespace app {

Theme Theme::forMode(ThemeMode mode)
{
    // System 由 ThemeManager 解析后传入实际模式；这里兜底按浅色处理
    const bool d = (mode == ThemeMode::Dark);
    Theme t;

    // 取自软件 logo 的钴蓝 + 白色系：浅色主题是白底/浅灰蓝分隔 + 钴蓝强调；
    // 深色主题用 logo 上的深海军蓝做底，强调色仍保持钴蓝家族。
    if (d) {
        t.bg0 = QColor("#0b1220");
        t.bg1 = QColor("#111a2b");
        t.bg2 = QColor("#17233a");
        t.bg3 = QColor("#1e2d47");
        t.bg4 = QColor("#273a59");

        t.line = QColor("#32496b");
        t.lineSoft = QColor("#24364f");

        t.text0 = QColor("#eaf1fb");
        t.text1 = QColor("#c5d3e6");
        t.text2 = QColor("#8ea3bf");
        t.text3 = QColor("#6b809d");

        t.accent = QColor("#3b7bff");       // 深底上的钴蓝，保证可读性
        t.accentSoft = QColor("#142b57");
        t.blue = QColor("#5abffe");
        t.blueSoft = QColor("#12314a");
        t.green = QColor("#2dc579");
        t.greenSoft = QColor("#123326");
        t.yellow = QColor("#fec42f");
        t.red = QColor("#fe4a50");
        t.purple = QColor("#a78bfa");
        t.cyan = QColor("#4fd1c5");
    } else {
        t.bg0 = QColor("#eef2f8");          // 画布/窗口最外层
        t.bg1 = QColor("#f7f9fc");          // 面板内容
        t.bg2 = QColor("#ffffff");          // 输入框、菜单、工具栏
        t.bg3 = QColor("#eaf0f8");          // 表头、组框标题、按钮
        t.bg4 = QColor("#dce6f5");          // 悬停/高亮底

        t.line = QColor("#d5deeb");
        t.lineSoft = QColor("#e8eef7");

        t.text0 = QColor("#1d2a37");
        t.text1 = QColor("#3b4a5c");
        t.text2 = QColor("#6b7a8f");
        t.text3 = QColor("#9aa8ba");

        t.accent = QColor("#1a5eff");       // logo 主色：钴蓝
        t.accentSoft = QColor("#e6edff");
        t.blue = QColor("#1171e6");
        t.blueSoft = QColor("#e3f0ff");
        t.green = QColor("#0e9d56");
        t.greenSoft = QColor("#e3f7ed");
        t.yellow = QColor("#b77900");
        t.red = QColor("#d92d32");
        t.purple = QColor("#5b4bc4");
        t.cyan = QColor("#0b8fa3");
    }

    return t;
}

QString themeModeToString(ThemeMode mode)
{
    switch (mode) {
    case ThemeMode::Light:
        return QStringLiteral("light");
    case ThemeMode::Dark:
        return QStringLiteral("dark");
    case ThemeMode::System:
        return QStringLiteral("system");
    }
    return QStringLiteral("light");
}

ThemeMode themeModeFromString(const QString &value, ThemeMode fallback)
{
    const QString v = value.trimmed().toLower();
    if (v == QLatin1String("light"))
        return ThemeMode::Light;
    if (v == QLatin1String("dark"))
        return ThemeMode::Dark;
    if (v == QLatin1String("system"))
        return ThemeMode::System;
    return fallback;
}

} // namespace app
