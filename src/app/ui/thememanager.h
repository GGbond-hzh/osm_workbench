// ============================================================================
// thememanager.h —— 主题单例
// 所属：src/app/ui（osm_workbench 可执行目标）
//
// 作用：持有当前 Theme，提供 setMode()/toggle() 切换，并把主题应用到整个
//       QApplication（QPalette + 全局 QSS），切换时发出 themeChanged()。
// 思路：QPalette 负责语义配色（能自动传播到所有 top-level 窗口，含原生
//       QFileDialog/QMessageBox）；QSS 只负责 palette 表达不出的扁平外观
//       （停靠标题栏、菜单、工具栏悬停、表头、滚动条、深色 tooltip）。
//       两者都不管的「自绘控件」必须自己连 themeChanged -> update()。
// 调用：main.cpp 启动时 apply() 一次；MainWindow 的「视图 → 主题」调用
//       setMode()/toggle()。
// ============================================================================

#pragma once

#include "theme.h"

#include <QObject>
#include <QPalette>
#include <QString>

namespace app {

class ThemeManager : public QObject
{
    Q_OBJECT
public:
    // 全局唯一实例（函数内静态对象，线程安全的懒初始化）
    static ThemeManager &instance();

    ThemeMode mode() const { return m_mode; }
    // System 模式下实际生效的深/浅模式（菜单与状态提示用）
    ThemeMode effectiveMode() const { return m_effectiveMode; }
    const Theme &theme() const { return m_theme; }

    // 切换主题并立即应用到 QApplication；mode 未变化时不做任何事
    void setMode(ThemeMode mode);
    // 在深色/浅色之间切换；当前是 System 时按实际生效模式切换
    void toggle();

    // 强制把当前主题应用一次。startup 时调用：此时 mode 还是默认值，
    // setMode() 会因「未变化」提前返回，palette/QSS 就永远不会被设置。
    void applyCurrent();

    // 构造 palette / QSS（静态，便于单元测试与独立复用）
    static QPalette buildPalette(const Theme &t);
    static QString buildStyleSheet(const Theme &t);

signals:
    // 主题已生效。自绘控件（画布、委托、状态圆点、统计卡片）需在此信号
    // 上调用 update() 重绘，否则颜色不会跟随切换。
    void themeChanged();

private:
    ThemeManager();
    void apply();
    void installSystemHook();
    static ThemeMode systemMode();

    ThemeMode m_mode = ThemeMode::Light;
    ThemeMode m_effectiveMode = ThemeMode::Light;
    Theme m_theme;
    bool m_systemHookInstalled = false;
};

} // namespace app
