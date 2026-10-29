// ============================================================================
// theme.cpp —— 深浅两套色板的具体取值
// 所属：src/app/ui（osm_workbench 可执行目标）
//
// 作用：实现 Theme::forMode() 与主题模式的字符串互转。
// 思路：色值直接沿用原 QML 主题（Main.qml:42-60），保证重做后视觉延续；
//       深浅两套一一对应，只有色值不同，无结构差异。
// 调用：ThemeManager::setMode() 内部调用 forMode()。
// ============================================================================

#include "theme.h"

namespace app {

Theme Theme::forMode(ThemeMode mode)
{
    const bool d = (mode == ThemeMode::Dark);
    Theme t;

    t.bg0 = QColor(d ? "#1e1e1e" : "#f1f2f4");
    t.bg1 = QColor(d ? "#252526" : "#fafafa");
    t.bg2 = QColor(d ? "#2d2d30" : "#ffffff");
    t.bg3 = QColor(d ? "#333337" : "#eef0f3");
    t.bg4 = QColor(d ? "#3a3a3f" : "#e3e6ea");

    t.line = QColor(d ? "#414146" : "#d5d8dd");
    t.lineSoft = QColor(d ? "#333338" : "#e8eaed");

    t.text0 = QColor(d ? "#ededed" : "#202124");
    t.text1 = QColor(d ? "#c9c9c9" : "#45474b");
    t.text2 = QColor(d ? "#999999" : "#75787e");
    t.text3 = QColor(d ? "#777777" : "#9a9da3");

    t.accent = QColor(d ? "#ff7c34" : "#e8620c");
    t.accentSoft = QColor(d ? "#3b2a21" : "#fbe9dc");
    t.blue = QColor(d ? "#4aa8ff" : "#1976d2");
    t.blueSoft = QColor(d ? "#213244" : "#e3f0fb");
    t.green = QColor(d ? "#67cf7a" : "#218739");
    t.greenSoft = QColor(d ? "#223628" : "#e5f4e9");
    t.yellow = QColor(d ? "#f2c94c" : "#a77900");
    t.red = QColor(d ? "#ef6a64" : "#c63c36");
    t.purple = QColor(d ? "#b48cff" : "#7048b6");
    t.cyan = QColor(d ? "#4fd1c5" : "#087f78");

    return t;
}

QString themeModeToString(ThemeMode mode)
{
    return mode == ThemeMode::Light ? QStringLiteral("light") : QStringLiteral("dark");
}

ThemeMode themeModeFromString(const QString &value, ThemeMode fallback)
{
    const QString v = value.trimmed().toLower();
    if (v == QLatin1String("light"))
        return ThemeMode::Light;
    if (v == QLatin1String("dark"))
        return ThemeMode::Dark;
    return fallback;
}

} // namespace app
