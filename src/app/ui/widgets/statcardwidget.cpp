// ============================================================================
// statcardwidget.cpp —— 统计卡片实现
// 所属：src/app/ui/widgets（osm_workbench 可执行目标）
//
// 作用：实现卡片的自绘背景、色条与三行文字的配色刷新。
// 思路：文字颜色一律通过 QPalette 设置（QLabel 的前景色角色是 WindowText），
//       这样不需要为每个标签写 QSS；卡片背景用 QPainter 画圆角矩形 + 左侧
//       3px 色条，色条颜色跟随数值色，便于一眼区分不同指标。
// 调用：OverviewDock::refresh() 调用 setValue()/setPlaceholder()。
// ============================================================================

#include "statcardwidget.h"

#include "ui/thememanager.h"

#include <QLabel>
#include <QPainter>
#include <QVBoxLayout>

namespace app {

namespace {

// 把标签文字染成指定颜色（走调色板而非局部 QSS，保证随主题切换刷新）
void tintLabel(QLabel *label, const QColor &color)
{
    QPalette p = label->palette();
    p.setColor(QPalette::WindowText, color);
    p.setColor(QPalette::Text, color);
    label->setPalette(p);
    label->setForegroundRole(QPalette::WindowText);
}

QFont scaled(const QFont &base, double factor, bool bold = false)
{
    QFont f = base;
    f.setPointSizeF(qMax(6.0, base.pointSizeF() * factor));
    f.setBold(bold);
    return f;
}

} // namespace

StatCardWidget::StatCardWidget(const QString &title, QWidget *parent)
    : QFrame(parent)
{
    setMinimumHeight(72);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);

    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(12, 7, 10, 8);
    layout->setSpacing(1);

    m_title = new QLabel(title, this);
    m_title->setFont(scaled(font(), 0.84));
    layout->addWidget(m_title);

    m_value = new QLabel(QStringLiteral("--"), this);
    m_value->setFont(scaled(font(), 1.5, true));
    layout->addWidget(m_value);

    m_note = new QLabel(QString(), this);
    m_note->setFont(scaled(font(), 0.78));
    m_note->setVisible(false);
    layout->addWidget(m_note);

    layout->addStretch(1);

    connect(&ThemeManager::instance(), &ThemeManager::themeChanged,
            this, &StatCardWidget::applyTheme);
    applyTheme();
}

void StatCardWidget::setValue(const QString &text, const QColor &color)
{
    m_valueColor = color;
    m_value->setText(text);
    applyTheme();
}

void StatCardWidget::setNote(const QString &note)
{
    m_note->setText(note);
    m_note->setVisible(!note.isEmpty());
}

void StatCardWidget::setPlaceholder(const QString &text)
{
    m_valueColor = QColor();
    m_value->setText(text);
    applyTheme();
}

void StatCardWidget::applyTheme()
{
    const Theme &t = ThemeManager::instance().theme();
    tintLabel(m_title, t.text2);
    tintLabel(m_value, m_valueColor.isValid() ? m_valueColor : t.text0);
    tintLabel(m_note, t.text3);
    update(); // 背景与色条在 paintEvent 中按当前主题重绘
}

void StatCardWidget::paintEvent(QPaintEvent *event)
{
    Q_UNUSED(event);
    const Theme &t = ThemeManager::instance().theme();

    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);

    const QRectF r = QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5);
    const auto color = m_valueColor.isValid() ? m_valueColor : t.text3;
    p.setPen(QPen(underMouse() ? color : t.line, 1.0));
    p.setBrush(t.bg2);
    p.drawRoundedRect(r, 9, 9);

    // A quiet accent bubble echoes the metric color without changing the palette.
    auto soft = color; soft.setAlpha(underMouse() ? 28 : 16);
    p.setPen(Qt::NoPen); p.setBrush(soft);
    p.drawEllipse(QRectF(r.right() - 29, r.top() + 7, 20, 20));
    soft.setAlpha(underMouse() ? 75 : 48);
    p.setBrush(soft); p.drawEllipse(QRectF(r.right() - 18, r.top() + 11, 4, 4));

    // 左侧 3px 色条：用数值色或最弱文字色，作为指标的类型标记
    p.setPen(Qt::NoPen);
    p.setBrush(m_valueColor.isValid() ? m_valueColor : t.text3);
    p.drawRoundedRect(QRectF(r.left() + 1, r.top() + 6, 3, r.height() - 12), 1.5, 1.5);
}

void StatCardWidget::enterEvent(QEnterEvent *event)
{
    QFrame::enterEvent(event); update();
}

void StatCardWidget::leaveEvent(QEvent *event)
{
    QFrame::leaveEvent(event); update();
}

} // namespace app
