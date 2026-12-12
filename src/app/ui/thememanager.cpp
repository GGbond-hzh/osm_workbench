// ============================================================================
// thememanager.cpp —— 主题应用实现（QPalette + 全局 QSS）
// 所属：src/app/ui（osm_workbench 可执行目标）
//
// 作用：buildPalette() 把语义色映射到 QPalette 角色；buildStyleSheet() 生成
//       扁平化 QSS；apply() 把两者交给 QApplication。
// 思路：QSS 用 @token@ 占位再由 replace 替换，避免用 arg() 时大量 %% 转义。
//       选择器只覆盖自家控件，避免影响 QFileDialog 等的原生观感。
// 调用：instance().setMode() / main.cpp 启动应用。
// ============================================================================

#include "thememanager.h"

#include <QApplication>
#include <QEvent>
#include <QStyleHints>
#include <QWidget>

#ifdef Q_OS_WIN
#  include <qt_windows.h>
#  include <dwmapi.h>
#endif

namespace app {

namespace {

#ifdef Q_OS_WIN

// Windows 10 1809~1903 用属性 19，1903 之后用 20。两个都试，失败无副作用。
void applyTitleBarTheme(QWidget *w, bool dark, const QColor &caption, const QColor &captionText)
{
    if (!w || !w->isWindow())
        return;
    // WinIdChange also fires when Qt releases a native handle. Calling winId()
    // from that event would create a new window during teardown or reparenting.
    if (QGuiApplication::platformName() != QLatin1String("windows"))
        return;
    const HWND hwnd = reinterpret_cast<HWND>(w->internalWinId());
    if (!hwnd)
        return;

    const BOOL value = dark ? TRUE : FALSE;
    if (FAILED(DwmSetWindowAttribute(hwnd, 20, &value, sizeof(value))))
        DwmSetWindowAttribute(hwnd, 19, &value, sizeof(value));

    // DWMWA_CAPTION_COLOR(35) / DWMWA_TEXT_COLOR(36)：Windows 11 起可显式指定
    // 标题栏底色。只设深色标志还不够——系统开启了「标题栏显示主题色」时，
    // 标题栏会顶着一条亮蓝，与深色界面非常割裂。颜色是 COLORREF(0x00BBGGRR)。
    // 老系统上这两个调用直接失败返回，不影响前面的深色标志。
    const COLORREF captionRef = RGB(caption.red(), caption.green(), caption.blue());
    const COLORREF textRef = RGB(captionText.red(), captionText.green(), captionText.blue());
    DwmSetWindowAttribute(hwnd, 35, &captionRef, sizeof(captionRef));
    DwmSetWindowAttribute(hwnd, 36, &textRef, sizeof(textRef));
}

// 标题栏属于窗口的非客户区，Qt 的 palette/QSS 都管不到，不处理的话深色界面
// 会顶着一条亮色系统标题栏。这里挂在 qApp 上过滤 Show/WinIdChange，因此
// 之后才弹出的消息框等顶层窗口也会一并处理。
class TitleBarThemeFilter : public QObject
{
public:
    bool dark = true;
    QColor caption;
    QColor captionText;

protected:
    bool eventFilter(QObject *watched, QEvent *event) override
    {
        if (event->type() == QEvent::Show || event->type() == QEvent::WinIdChange) {
            if (auto *widget = qobject_cast<QWidget *>(watched))
                applyTitleBarTheme(widget, dark, caption, captionText);
        }
        return QObject::eventFilter(watched, event);
    }
};

#endif // Q_OS_WIN

} // namespace

ThemeManager &ThemeManager::instance()
{
    static ThemeManager manager;
    return manager;
}

ThemeManager::ThemeManager()
    : m_theme(Theme::forMode(ThemeMode::Light))
{
    installSystemHook();
}

ThemeMode ThemeManager::systemMode()
{
    if (qApp && qApp->styleHints()
        && qApp->styleHints()->colorScheme() == Qt::ColorScheme::Dark)
        return ThemeMode::Dark;
    return ThemeMode::Light;
}

void ThemeManager::installSystemHook()
{
    if (m_systemHookInstalled || !qApp || !qApp->styleHints())
        return;
    m_systemHookInstalled = true;
    connect(qApp->styleHints(), &QStyleHints::colorSchemeChanged, this,
            [this](Qt::ColorScheme) {
                if (m_mode != ThemeMode::System)
                    return;
                apply();
                emit themeChanged();
            });
}

void ThemeManager::setMode(ThemeMode mode)
{
    if (m_mode == mode)
        return;
    m_mode = mode;
    apply();
    emit themeChanged();
}

void ThemeManager::toggle()
{
    const ThemeMode current = m_effectiveMode;
    setMode(current == ThemeMode::Dark ? ThemeMode::Light : ThemeMode::Dark);
}

void ThemeManager::applyCurrent()
{
    installSystemHook();
    apply();
}

void ThemeManager::apply()
{
    if (!qApp)
        return;
    m_effectiveMode = (m_mode == ThemeMode::System) ? systemMode() : m_mode;
    m_theme = Theme::forMode(m_effectiveMode);
    qApp->setPalette(buildPalette(m_theme));
    qApp->setStyleSheet(buildStyleSheet(m_theme));

#ifdef Q_OS_WIN
    static TitleBarThemeFilter *filter = nullptr;
    if (!filter) {
        filter = new TitleBarThemeFilter;
        qApp->installEventFilter(filter);
    }
    filter->dark = (m_effectiveMode == ThemeMode::Dark);
    filter->caption = m_theme.bg2;
    filter->captionText = m_theme.text0;
    const QList<QWidget *> topLevels = qApp->topLevelWidgets();
    for (QWidget *w : topLevels)
        applyTitleBarTheme(w, filter->dark, filter->caption, filter->captionText);
#endif
}

QPalette ThemeManager::buildPalette(const Theme &t)
{
    QPalette p;

    // 底与前景
    p.setColor(QPalette::Window, t.bg1);
    p.setColor(QPalette::WindowText, t.text0);
    p.setColor(QPalette::Base, t.bg2);
    p.setColor(QPalette::AlternateBase, t.bg1);
    p.setColor(QPalette::Text, t.text0);
    p.setColor(QPalette::Button, t.bg3);
    p.setColor(QPalette::ButtonText, t.text0);
    p.setColor(QPalette::BrightText, t.red);

    // 选中与链接
    p.setColor(QPalette::Highlight, t.accent);
    p.setColor(QPalette::HighlightedText, QColor("#ffffff"));
    p.setColor(QPalette::Link, t.blue);
    p.setColor(QPalette::LinkVisited, t.blue);

    // 提示与占位
    p.setColor(QPalette::ToolTipBase, t.bg3);
    p.setColor(QPalette::ToolTipText, t.text0);
    p.setColor(QPalette::PlaceholderText, t.text3);

    // 3D 边框系（QFrame/QGroupBox 等的描边）
    p.setColor(QPalette::Light, t.bg4);
    p.setColor(QPalette::Midlight, t.bg3);
    p.setColor(QPalette::Mid, t.line);
    p.setColor(QPalette::Dark, t.line);
    p.setColor(QPalette::Shadow, t.bg0);

    // 禁用态：统一退到最弱文字色
    p.setColor(QPalette::Disabled, QPalette::Text, t.text3);
    p.setColor(QPalette::Disabled, QPalette::WindowText, t.text3);
    p.setColor(QPalette::Disabled, QPalette::ButtonText, t.text3);
    p.setColor(QPalette::Disabled, QPalette::Highlight, t.bg4);
    p.setColor(QPalette::Disabled, QPalette::HighlightedText, t.text3);

    return p;
}

QString ThemeManager::buildStyleSheet(const Theme &t)
{
    static const char *kTemplate = R"QSS(
QMainWindow::separator { background: @line@; width: 4px; height: 4px; }
QMainWindow::separator:hover { background: @accent@; }

QDockWidget { border: 1px solid @line@; }
QDockWidget::title {
    background: @bg3@;
    color: @text1@;
    padding: 5px 8px;
    border-bottom: 1px solid @line@;
    text-align: left;
}
QDockWidget::close-button, QDockWidget::float-button {
    background: transparent;
    border: none;
    padding: 0px;
    icon-size: 12px;
}
QDockWidget::close-button:hover, QDockWidget::float-button:hover { background: @bg4@; border-radius: 3px; }

QToolBar { background: @bg2@; border: none; border-bottom: 1px solid @line@; spacing: 1px; padding: 3px; }
QToolBar::separator { background: @line@; width: 1px; margin: 4px 5px; }
QToolButton { background: transparent; border: 1px solid transparent; border-radius: 6px; padding: 3px 6px; color: @text0@; }
QToolButton:hover { background: @bg4@; border-color: @line@; }
QToolButton:pressed { background: @bg3@; }
QToolButton:checked { background: @accentSoft@; border-color: @accent@; color: @accent@; }
QToolButton:disabled { color: @text3@; }
QToolBar QToolButton { min-height: 18px; padding: 4px 6px; }
QToolButton:focus { border-color: @accent@; }
QToolButton[componentSwitch="true"], QToolButton#ToolboxLauncher {
    border-radius: 12px; padding: 4px 9px;
}
QToolButton[componentSwitch="true"]:hover, QToolButton[componentSwitch="true"]:pressed {
    background: transparent; border-color: @lineSoft@;
}
QToolButton[componentSwitch="true"]:checked {
    background: transparent; border-color: transparent; color: @text0@; font-weight: bold;
}
QToolButton[componentSwitch="true"]:focus {
    border-color: @accent@;
}
QToolButton#ToolboxLauncher:checked {
    background: @bg4@; border-color: @line@; color: @text0@; font-weight: bold;
}
QToolButton#QuickToolboxItem {
    background: @bg3@; border: 1px solid @lineSoft@; border-radius: 12px; padding: 4px 11px; text-align: left;
}
QToolButton#QuickToolboxItem:hover, QToolButton#QuickToolboxItem:focus {
    background: @accentSoft@; border-color: @line@;
}
QToolButton#QuickToolboxItem:focus, QToolButton#ToolboxLauncher:focus { border-color: @accent@; }

QStatusBar { background: @bg2@; border-top: 1px solid @line@; color: @text1@; }
QStatusBar::item { border: none; }

QHeaderView::section {
    background: @bg3@;
    color: @text2@;
    padding: 5px 8px;
    border: none;
    border-right: 1px solid @line@;
    border-bottom: 1px solid @line@;
}
QTableView, QTreeView, QListView {
    background: @bg1@;
    alternate-background-color: @bg2@;
    color: @text0@;
    border: none;
    gridline-color: @lineSoft@;
    selection-background-color: @accentSoft@;
    selection-color: @text0@;
    outline: none;
}
QTableView::item, QTreeView::item { padding: 2px 4px; border: none; }
QTableView::item:selected, QTreeView::item:selected { background: @accentSoft@; color: @text0@; }
QTreeWidget#FileLayerTree::item { min-height: 26px; }
QTableView::item:focus, QTreeView::item:focus, QListView::item:focus { outline: 1px solid @accent@; }

QFrame#MapPickPreview { background: @bg2@; border: 1px solid @line@; border-radius: 10px; }
/* 画布查找栏：浮在地图上，底色与 MapPickPreview 同源，边框拉开层次 */
QFrame#FeatureFindBar { background: @bg2@; border: 1px solid @line@; border-radius: 10px; }
QLabel#FindStatus { color: @text2@; }
QToolButton#FindPrev, QToolButton#FindNext, QToolButton#FindClose { border: 1px solid transparent; }
QLabel#MapPickTitle { color: @text0@; font-weight: bold; }
QLabel#MapPickMetadata, QLabel#TopologyFilterCount, QLabel#AttributeFilterCount { color: @text2@; }
QListWidget#MapPickCandidates { background: @bg1@; border: 1px solid @lineSoft@; border-radius: 5px; }
QListWidget#MapPickCandidates::item { min-height: 22px; padding: 1px 4px; }
QListWidget#MapPickCandidates::item:hover:!selected { background: @bg4@; }

QScrollBar:vertical { background: transparent; width: 10px; margin: 0px; }
QScrollBar::handle:vertical { background: @bg4@; border-radius: 5px; min-height: 26px; }
QScrollBar::handle:vertical:hover { background: @text3@; }
QScrollBar:horizontal { background: transparent; height: 10px; margin: 0px; }
QScrollBar::handle:horizontal { background: @bg4@; border-radius: 5px; min-width: 26px; }
QScrollBar::handle:horizontal:hover { background: @text3@; }
QScrollBar::add-line, QScrollBar::sub-line { width: 0px; height: 0px; background: none; border: none; }
QScrollBar::add-page, QScrollBar::sub-page { background: none; }

QToolTip { background: @bg3@; color: @text0@; border: 1px solid @line@; padding: 4px 7px; }

QGroupBox { border: 1px solid @line@; border-radius: 7px; margin-top: 12px; padding-top: 8px; }
QGroupBox::title { subcontrol-origin: margin; subcontrol-position: top left; left: 10px; padding: 0 4px; color: @text2@; }

QLineEdit, QPlainTextEdit, QTextEdit {
    background: @bg2@;
    color: @text0@;
    border: 1px solid @line@;
    border-radius: 6px;
    padding: 3px 6px;
    selection-background-color: @accent@;
    selection-color: #ffffff;
}
QLineEdit:focus, QPlainTextEdit:focus, QTextEdit:focus { border-color: @accent@; }

QPushButton {
    background: @bg3@;
    color: @text0@;
    border: 1px solid @line@;
    border-radius: 4px;
    padding: 5px 14px;
    min-width: 64px;
}
QPushButton:hover { background: @bg4@; }
QPushButton:pressed { background: @bg2@; }
QPushButton:default, QPushButton:focus { border-color: @accent@; }
QPushButton:disabled { color: @text3@; background: @bg2@; }

QProgressBar { background: @bg3@; border: none; border-radius: 3px; min-height: 6px; max-height: 6px; }
QProgressBar::chunk { background: @accent@; border-radius: 3px; }

/* Workspace components: readable hierarchy without consuming map space. */
QDockWidget#ToolboxDock::title { background: @bg2@; color: @text0@; padding: 8px 10px; }
QLabel#ToolboxSectionTitle { color: @text1@; font-weight: bold; }
QLabel#ToolboxCountBadge { color: @accent@; background: @accentSoft@; border-radius: 8px; padding: 3px 7px; font-size: 11px; }
QLabel#ToolboxDescription { color: @text2@; background: @bg2@; border: 1px solid @lineSoft@; border-radius: 8px; padding: 8px; }
QLabel#ToolboxEmpty { color: @text2@; padding: 16px 4px; }
QLabel#QualityNextStep { background: @bg2@; border: 1px solid @lineSoft@; border-radius: 7px; padding: 8px; color: @text1@; }
QLabel#QualityAssessmentNotice, QLabel#EditValidationHint { color: @text2@; }
QFrame#TaskProgressCard { background: @bg2@; border: 1px solid @lineSoft@; border-left: 3px solid @accent@; border-radius: 7px; }
QLabel#TaskProgressTitle { color: @text0@; font-weight: bold; font-size: 12px; }
QLabel#TaskProgressPercent { color: @accent@; font-size: 14px; font-weight: bold; }
QLabel#TaskProgressDetail { color: @text2@; font-size: 11px; }
QProgressBar#TaskProgressBar { background: @bg4@; min-height: 8px; max-height: 8px; border-radius: 4px; }
QProgressBar#TaskProgressBar::chunk { background: @accent@; border-radius: 4px; }
QToolButton#TaskCancelButton { border: 1px solid @line@; padding: 3px 8px; border-radius: 6px; }

QCheckBox, QRadioButton { color: @text0@; spacing: 6px; }
QCheckBox::indicator, QRadioButton::indicator { width: 14px; height: 14px; }
QCheckBox::indicator:unchecked { border: 1px solid @line@; background: @bg2@; border-radius: 3px; }
QCheckBox::indicator:checked { border: 1px solid @accent@; background: @accent@; border-radius: 3px; }
QCheckBox::indicator:disabled { border-color: @lineSoft@; }
)QSS";

    // 占位替换：先长后短，避免 @bg1@ 误伤 @bg10@ 之类（当前无此 key，保留习惯）
    struct Token { const char *name; QColor color; };
    const Token tokens[] = {
        { "@bg0@", t.bg0 },         { "@bg1@", t.bg1 },
        { "@bg2@", t.bg2 },         { "@bg3@", t.bg3 },
        { "@bg4@", t.bg4 },         { "@line@", t.line },
        { "@lineSoft@", t.lineSoft }, { "@text0@", t.text0 },
        { "@text1@", t.text1 },     { "@text2@", t.text2 },
        { "@text3@", t.text3 },     { "@accent@", t.accent },
        { "@accentSoft@", t.accentSoft }, { "@blue@", t.blue },
        { "@green@", t.green },     { "@yellow@", t.yellow },
        { "@red@", t.red },
    };

    QString qss = QString::fromUtf8(kTemplate);
    for (const Token &tok : tokens)
        qss.replace(QLatin1String(tok.name), tok.color.name());
    return qss;
}

} // namespace app
