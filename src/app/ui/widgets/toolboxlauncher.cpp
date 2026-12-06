#include "toolboxlauncher.h"

#include "ui/thememanager.h"

#include <QAction>
#include <QFrame>
#include <QGraphicsOpacityEffect>
#include <QGuiApplication>
#include <QKeyEvent>
#include <QPainter>
#include <QParallelAnimationGroup>
#include <QPropertyAnimation>
#include <QScreen>
#include <QSequentialAnimationGroup>
#include <QVBoxLayout>
#include <QtMath>

namespace app {
namespace {

class QuickToolboxPopup final : public QFrame
{
public:
    explicit QuickToolboxPopup(QWidget *parent)
        : QFrame(parent, Qt::Popup | Qt::FramelessWindowHint)
    {
        setObjectName(QStringLiteral("QuickToolboxPopup"));
        setAttribute(Qt::WA_TranslucentBackground);
    }

protected:
    void paintEvent(QPaintEvent *) override
    {
        const auto &theme = ThemeManager::instance().theme();
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        painter.setBrush(theme.bg2);
        painter.setPen(theme.line);
        painter.drawRoundedRect(QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5), 12, 12);
    }
};

} // namespace

ToolboxLauncher::ToolboxLauncher(QAction *toolbox, const QList<QAction *> &commands, QWidget *parent)
    : QToolButton(parent), m_popup(new QuickToolboxPopup(this)),
      m_reveal(new QParallelAnimationGroup(this))
{
    setObjectName(QStringLiteral("ToolboxLauncher"));
    setText(toolbox->iconText());
    setAccessibleName(toolbox->text());
    setToolTip(tr("展开工具箱快捷操作"));
    setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    setIconSize(QSize(18, 18));
    setCheckable(true);
    setFocusPolicy(Qt::StrongFocus);

    m_popup->installEventFilter(this);
    auto *layout = new QVBoxLayout(m_popup);
    layout->setContentsMargins(8, 8, 8, 8);
    layout->setSpacing(4);
    QList<QAction *> actions = {toolbox};
    actions.append(commands);
    for (QAction *action : actions) {
        if (!action)
            continue;
        auto *entry = new QToolButton(m_popup);
        entry->setObjectName(QStringLiteral("QuickToolboxItem"));
        entry->setDefaultAction(action);
        entry->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
        entry->setFocusPolicy(Qt::StrongFocus);
        entry->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        connect(action, &QAction::triggered, m_popup, &QWidget::hide);

        auto *opacity = new QGraphicsOpacityEffect(entry);
        opacity->setOpacity(0);
        entry->setGraphicsEffect(opacity);
        auto *row = new QWidget(m_popup);
        auto *rowLayout = new QVBoxLayout(row);
        rowLayout->setContentsMargins(0, 0, 0, 0);
        rowLayout->addWidget(entry);
        layout->addWidget(row);

        auto *fade = new QPropertyAnimation(opacity, "opacity");
        fade->setDuration(170);
        fade->setStartValue(0.0);
        fade->setEndValue(1.0);
        fade->setEasingCurve(QEasingCurve::OutCubic);
        auto *rise = new QPropertyAnimation(entry, "pos");
        rise->setDuration(200);
        rise->setStartValue(QPoint(0, 9));
        rise->setEndValue(QPoint());
        rise->setEasingCurve(QEasingCurve::OutCubic);
        auto *together = new QParallelAnimationGroup;
        together->addAnimation(fade);
        together->addAnimation(rise);
        auto *sequence = new QSequentialAnimationGroup;
        sequence->addPause(m_entries.size() * 40);
        sequence->addAnimation(together);
        m_reveal->addAnimation(sequence);
        m_entries.append(entry);
    }
    m_rotation.setDuration(180);
    m_rotation.setEasingCurve(QEasingCurve::InOutCubic);
    connect(&m_rotation, &QVariantAnimation::valueChanged, this,
            [this](const QVariant &angle) { updateIcon(angle.toReal()); });
    connect(this, &QToolButton::toggled, this, [this](bool expanded) {
        const qreal current = m_rotation.currentValue().toReal();
        m_rotation.stop();
        m_rotation.setStartValue(current);
        m_rotation.setEndValue(expanded ? 45.0 : 0.0);
        m_rotation.start();
        if (expanded)
            openPopup();
        else
            m_popup->hide();
    });
    connect(&ThemeManager::instance(), &ThemeManager::themeChanged, this,
            [this] { updateIcon(m_rotation.currentValue().toReal()); });
    updateIcon(0);
}

void ToolboxLauncher::openPopup()
{
    m_popup->adjustSize();
    const QPoint below = mapToGlobal(QPoint(0, height() + 4));
    const auto *display = QGuiApplication::screenAt(below);
    const QRect available = (display ? display : screen())->availableGeometry();
    const QSize size = m_popup->size();
    const int x = qBound(available.left(), below.x(), qMax(available.left(), available.right() - size.width() + 1));
    const int y = below.y() + size.height() <= available.bottom() + 1
        ? below.y() : qMax(available.top(), mapToGlobal(QPoint()).y() - size.height() - 4);
    m_popup->move(x, y);
    for (auto *entry : m_entries)
        static_cast<QGraphicsOpacityEffect *>(entry->graphicsEffect())->setOpacity(0);
    m_popup->show();
    m_reveal->start();
    for (auto *entry : m_entries) {
        if (entry->isEnabled()) {
            entry->setFocus(Qt::PopupFocusReason);
            break;
        }
    }
}

bool ToolboxLauncher::eventFilter(QObject *watched, QEvent *event)
{
    if (watched == m_popup) {
        if (event->type() == QEvent::Hide) {
            m_reveal->stop();
            setChecked(false);
        }
        if (event->type() == QEvent::MouseButtonPress) {
            const auto *mouse = static_cast<QMouseEvent *>(event);
            if (rect().contains(mapFromGlobal(mouse->globalPosition().toPoint())))
                m_popup->setAttribute(Qt::WA_NoMouseReplay);
        }
        if (event->type() == QEvent::KeyPress && static_cast<QKeyEvent *>(event)->key() == Qt::Key_Escape) {
            m_popup->hide();
            setFocus(Qt::PopupFocusReason);
            return true;
        }
    }
    return QToolButton::eventFilter(watched, event);
}

void ToolboxLauncher::updateIcon(qreal angle)
{
    const int extent = 18;
    const qreal scale = devicePixelRatioF();
    QPixmap pixmap(qCeil(extent * scale), qCeil(extent * scale));
    pixmap.setDevicePixelRatio(scale);
    pixmap.fill(Qt::transparent);
    QPainter painter(&pixmap);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.translate(extent / 2.0, extent / 2.0);
    painter.rotate(angle);
    painter.setPen(QPen(ThemeManager::instance().theme().accent, 1.8, Qt::SolidLine, Qt::RoundCap));
    painter.drawLine(QPointF(-5, 0), QPointF(5, 0));
    painter.drawLine(QPointF(0, -5), QPointF(0, 5));
    painter.end();
    setIcon(QIcon(pixmap));
}

} // namespace app
