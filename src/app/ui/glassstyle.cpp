#include "glassstyle.h"

#include "thememanager.h"

#include <QAction>
#include <QConicalGradient>
#include <QEasingCurve>
#include <QElapsedTimer>
#include <QEvent>
#include <QHash>
#include <QMenu>
#include <QMenuBar>
#include <QPainter>
#include <QPainterPath>
#include <QProxyStyle>
#include <QScreen>
#include <QStyleOption>
#include <QTabBar>
#include <QTimer>
#include <QtMath>

namespace app {
namespace {

QColor translucent(QColor color, int alpha)
{
    color.setAlpha(qBound(0, alpha, 255));
    return color;
}

bool lightTheme()
{
    return ThemeManager::instance().mode() == ThemeMode::Light;
}

struct SelectionMotion : QObject {
    SelectionMotion(QWidget *widget, bool elastic)
        : QObject(widget), frames(widget), vertical(qobject_cast<QMenu *>(widget) != nullptr), spring(elastic)
    {}

    QRectF current() const
    {
        const qreal time = frames.progress();
        if (time >= 1.0)
            return target;
        const qreal progress = QEasingCurve(spring ? QEasingCurve::OutBack : QEasingCurve::InOutCubic)
                                   .valueForProgress(time);
        QRectF rect(from.topLeft() + (target.topLeft() - from.topLeft()) * progress,
                    from.size() + (target.size() - from.size()) * progress);
        if (spring) {
            const QPointF delta = target.center() - from.center();
            const qreal distance = qAbs(vertical ? delta.y() : delta.x());
            const qreal stretch = qMin(10.0, distance * 0.10) * qSin(time * M_PI);
            const qreal direction = (vertical ? delta.y() : delta.x()) < 0 ? -1 : 1;
            if (vertical)
                rect.adjust(0, -stretch * (1 - direction * 0.4), 0, stretch * (1 + direction * 0.4));
            else
                rect.adjust(-stretch * (1 - direction * 0.4), 0, stretch * (1 + direction * 0.4), 0);
        }
        return rect;
    }

    void select(const QRectF &rect)
    {
        if (target == rect)
            return;
        from = current();
        target = rect;
        if (!from.isEmpty() && !target.isEmpty())
            frames.start(spring ? 320 : 300);
        else
            frames.stop();
    }

    QRectF from;
    QRectF target;
    SliderClock frames;
    const bool vertical;
    const bool spring;
};

class GlassStyle final : public QProxyStyle
{
public:
    GlassStyle() : QProxyStyle(QStringLiteral("Fusion"))
    {
        clock.start();
        beamTimer.setInterval(42);
        connect(&beamTimer, &QTimer::timeout, this, [this] {
            bool visible = false;
            for (auto it = motions.cbegin(); it != motions.cend(); ++it) {
                if (qobject_cast<const QMenu *>(it.key()) && it.key()->isVisible()) {
                    const_cast<QWidget *>(it.key())->update();
                    visible = true;
                }
            }
            if (!visible)
                beamTimer.stop();
        });
    }

    QSize sizeFromContents(ContentsType type, const QStyleOption *option, const QSize &size,
                           const QWidget *widget) const override
    {
        QSize result = QProxyStyle::sizeFromContents(type, option, size, widget);
        if (type == CT_MenuBarItem)
            result = QSize(result.width() + 8, qMax(28, result.height() + 4));
        if (type == CT_MenuItem) {
            const auto *item = qstyleoption_cast<const QStyleOptionMenuItem *>(option);
            if (item && item->menuItemType != QStyleOptionMenuItem::Separator)
                result = QSize(result.width() + 10, qMax(28, result.height() + 4));
        }
        if (type == CT_TabBarTab) {
            const auto *tab = qstyleoption_cast<const QStyleOptionTab *>(option);
            if (tab && horizontal(*tab))
                result = QSize(result.width() + 8, qMax(29, result.height() + 2));
        }
        return result;
    }

    int pixelMetric(PixelMetric metric, const QStyleOption *option, const QWidget *widget) const override
    {
        if (metric == PM_MenuHMargin || metric == PM_MenuVMargin)
            return 4;
        if (metric == PM_SmallIconSize && (qobject_cast<const QMenu *>(widget) || qobject_cast<const QMenuBar *>(widget)))
            return 18;
        return QProxyStyle::pixelMetric(metric, option, widget);
    }

    void drawPrimitive(PrimitiveElement element, const QStyleOption *option, QPainter *painter,
                       const QWidget *widget) const override
    {
        const auto &theme = ThemeManager::instance().theme();
        if (element == PE_PanelMenu || element == PE_PanelMenuBar) {
            painter->fillRect(option->rect, theme.bg2);
            if (element == PE_PanelMenuBar) {
                painter->save();
                painter->setPen(theme.line);
                painter->drawLine(option->rect.bottomLeft(), option->rect.bottomRight());
                painter->restore();
            }
            return;
        }
        if (element == PE_FrameMenu) {
            painter->save();
            painter->setPen(theme.line);
            painter->setBrush(Qt::NoBrush);
            painter->drawRect(option->rect.adjusted(0, 0, -1, -1));
            painter->restore();
            return;
        }
        QProxyStyle::drawPrimitive(element, option, painter, widget);
    }

    void drawControl(ControlElement element, const QStyleOption *option, QPainter *painter,
                     const QWidget *widget) const override
    {
        if (element == CE_MenuBarItem || element == CE_MenuItem) {
            if (const auto *item = qstyleoption_cast<const QStyleOptionMenuItem *>(option)) {
                if (paintMenuItem(element, *item, *painter, widget))
                    return;
            }
        }
        if (element == CE_TabBarTab) {
            const auto *tab = qstyleoption_cast<const QStyleOptionTab *>(option);
            if (const auto *bar = qobject_cast<const QTabBar *>(widget); bar && tab && horizontal(*tab)) {
                paintTab(*tab, *painter, bar);
                return;
            }
        }
        QProxyStyle::drawControl(element, option, painter, widget);
    }

protected:
    bool eventFilter(QObject *watched, QEvent *event) override
    {
        if (event->type() == QEvent::Hide || event->type() == QEvent::Resize) {
            if (auto *motion = motions.value(qobject_cast<QWidget *>(watched)))
                motion->select({});
        }
        return QProxyStyle::eventFilter(watched, event);
    }

private:
    static bool horizontal(const QStyleOptionTab &tab)
    {
        return tab.shape == QTabBar::RoundedNorth || tab.shape == QTabBar::RoundedSouth
            || tab.shape == QTabBar::TriangularNorth || tab.shape == QTabBar::TriangularSouth;
    }

    SelectionMotion &motionFor(const QWidget *widget, bool elastic) const
    {
        if (auto *existing = motions.value(widget))
            return *existing;
        auto *owner = const_cast<QWidget *>(widget);
        auto *motion = new SelectionMotion(owner, elastic);
        motions.insert(widget, motion);
        owner->installEventFilter(const_cast<GlassStyle *>(this));
        connect(owner, &QObject::destroyed, this, [this, widget] { motions.remove(widget); });
        return *motion;
    }

    bool paintMenuItem(ControlElement element, const QStyleOptionMenuItem &item, QPainter &painter,
                       const QWidget *widget) const
    {
        const auto *menu = qobject_cast<const QMenu *>(widget);
        const auto *bar = qobject_cast<const QMenuBar *>(widget);
        if (!menu && !bar)
            return false;

        const QAction *active = menu ? menu->activeAction() : bar->activeAction();
        QRect target;
        if (active && active->isEnabled() && !active->isSeparator())
            target = menu ? menu->actionGeometry(const_cast<QAction *>(active))
                          : bar->actionGeometry(const_cast<QAction *>(active));
        if (!target.isValid() && (item.state & State_Selected) && (item.state & State_Enabled))
            target = item.rect;
        auto &motion = motionFor(widget, true);
        motion.select(target.isEmpty() ? QRectF()
                                      : QRectF(target).adjusted(menu ? 2 : 1, 2, menu ? -2 : -1, -2));
        const QRectF capsule = motion.current();
        const auto &theme = ThemeManager::instance().theme();

        if (item.menuItemType == QStyleOptionMenuItem::Separator) {
            painter.save();
            painter.setPen(theme.lineSoft);
            painter.drawLine(item.rect.left() + 9, item.rect.center().y(),
                             item.rect.right() - 9, item.rect.center().y());
            painter.restore();
        }

        painter.save();
        painter.setClipRect(item.rect, Qt::IntersectClip);
        painter.setRenderHint(QPainter::Antialiasing);
        if (menu && (item.state & State_Enabled) && item.menuItemType != QStyleOptionMenuItem::Separator) {
            const QRectF edge = QRectF(item.rect).adjusted(2.5, 2.5, -2.5, -2.5);
            painter.setPen(translucent(theme.accent, lightTheme() ? 15 : 24));
            painter.setBrush(Qt::NoBrush);
            painter.drawRoundedRect(edge, 8, 8);
            if (!beamTimer.isActive())
                beamTimer.start();
            paintBorderBeam(painter, edge, 8, theme.accent,
                            (clock.elapsed() / 42 * 42) * 0.16 + item.rect.top() * 1.2,
                            target == item.rect ? 1.0 : 0.22);
        }
        if (!capsule.isEmpty() && capsule.intersects(item.rect)) {
            QLinearGradient glass(capsule.topLeft(), capsule.bottomLeft());
            glass.setColorAt(0, translucent(theme.accent, lightTheme() ? 45 : 64));
            glass.setColorAt(1, translucent(theme.accent, lightTheme() ? 19 : 30));
            painter.setPen(translucent(lightTheme() ? theme.accent : Qt::white, lightTheme() ? 100 : 105));
            painter.setBrush(glass);
            painter.drawRoundedRect(capsule, capsule.height() / 2, capsule.height() / 2);
        }
        painter.restore();

        if (item.menuItemType != QStyleOptionMenuItem::Separator) {
            QStyleOptionMenuItem label(item);
            label.state &= ~(State_Selected | State_MouseOver | State_Sunken);
            if (bar)
                label.palette.setBrush(QPalette::Button, Qt::transparent);
            QProxyStyle::drawControl(element, &label, &painter, widget);
        }
        return true;
    }

    void paintTab(const QStyleOptionTab &tab, QPainter &painter, const QTabBar *bar) const
    {
        const auto &theme = ThemeManager::instance().theme();
        auto &motion = motionFor(bar, false);
        const QRect target = bar->tabRect(bar->currentIndex());
        motion.select(target.isEmpty() ? QRectF() : QRectF(target).adjusted(2, 2, -2, -3));
        const QRectF slider = motion.current();

        painter.save();
        painter.setClipRect(tab.rect, Qt::IntersectClip);
        painter.setRenderHint(QPainter::Antialiasing);
        painter.setPen(Qt::NoPen);
        painter.setBrush(theme.bg3);
        painter.drawRect(tab.rect);
        if (slider.adjusted(-4, -4, 4, 4).intersects(tab.rect) && !slider.isEmpty())
            paintSelectionSlider(painter, slider, QColor(250, 252, 255));
        QStyleOptionTab label(tab);
        label.state &= ~State_HasFocus;
        QFont font = painter.font();
        font.setBold(tab.state.testFlag(State_Selected));
        painter.setFont(font);
        label.fontMetrics = QFontMetrics(font);
        const QColor darkText(30, 45, 70);
        const auto drawLabel = [&](const QColor &text) {
            label.palette.setColor(QPalette::WindowText, text);
            label.palette.setColor(QPalette::ButtonText, text);
            QProxyStyle::drawControl(CE_TabBarTabLabel, &label, &painter, bar);
        };
        if (lightTheme() || !slider.intersects(tab.rect)) {
            drawLabel(theme.text1);
        } else if (slider.contains(QRectF(tab.rect).adjusted(8, 5, -8, -5))) {
            drawLabel(darkText);
        } else {
            QPainterPath white;
            white.addRoundedRect(slider, 12, 12);
            QPainterPath tabArea;
            tabArea.addRect(tab.rect);
            painter.save();
            painter.setClipPath(tabArea.subtracted(white), Qt::IntersectClip);
            drawLabel(theme.text1);
            painter.restore();
            painter.setClipPath(white, Qt::IntersectClip);
            drawLabel(darkText);
        }
        painter.restore();
        if (tab.state.testFlag(State_HasFocus)) {
            painter.save();
            painter.setRenderHint(QPainter::Antialiasing);
            painter.setPen(QPen(theme.accent, 1, Qt::DotLine));
            painter.setBrush(Qt::NoBrush);
            painter.drawRoundedRect(QRectF(tab.rect).adjusted(3, 3, -3, -4), 10, 10);
            painter.restore();
        }
    }

    mutable QHash<const QWidget *, SelectionMotion *> motions;
    mutable QTimer beamTimer;
    QElapsedTimer clock;
};

} // namespace

QStyle *createGlassStyle()
{
    return new GlassStyle;
}

SliderClock::SliderClock(QWidget *widget) : m_widget(widget)
{
    m_timer.setTimerType(Qt::PreciseTimer);
    QObject::connect(&m_timer, &QTimer::timeout, widget, [this] {
        if (!m_widget->isVisible() || progress() >= 1.0)
            stop();
        m_widget->update();
    });
}

void SliderClock::start(int duration)
{
    m_duration = duration;
    m_elapsed.start();
    const auto *screen = m_widget->screen();
    const qreal framesPerSecond = qMax(120.0, screen ? screen->refreshRate() : 0.0);
    m_timer.start(qMax(1, int(1000.0 / framesPerSecond)));
}

void SliderClock::stop()
{
    m_timer.stop();
    m_elapsed.invalidate();
}

qreal SliderClock::progress() const
{
    return m_elapsed.isValid()
        ? qMin(1.0, m_elapsed.nsecsElapsed() / (m_duration * 1000000.0))
        : 1.0;
}

void paintSelectionSlider(QPainter &painter, const QRectF &rect, const QColor &fill)
{
    if (rect.isEmpty())
        return;
    painter.save();
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setPen(Qt::NoPen);
    for (int blur = 3; blur > 0; --blur) {
        painter.setBrush(translucent(Qt::black, lightTheme() ? 12 : 18));
        painter.drawRoundedRect(rect.translated(0, 1).adjusted(-blur, -blur, blur, blur),
                                12 + blur, 12 + blur);
    }
    painter.setBrush(fill);
    painter.drawRoundedRect(rect, 12, 12);
    painter.restore();
}

void paintFrostedSurface(QPainter &painter, const QRectF &rect, qreal radius,
                         const QColor &accent, const QPointF &light, qreal intensity)
{
    const auto &theme = ThemeManager::instance().theme();
    painter.save();
    painter.setRenderHint(QPainter::Antialiasing);
    QPainterPath path;
    path.addRoundedRect(rect, radius, radius);
    QLinearGradient frost(rect.topLeft(), rect.bottomRight());
    frost.setColorAt(0, translucent(theme.bg4, 235));
    frost.setColorAt(0.55, translucent(theme.bg2, 225));
    frost.setColorAt(1, translucent(theme.bg2, 190));
    painter.fillPath(path, frost);
    painter.strokePath(path, QPen(theme.lineSoft, 1));

    if (intensity > 0) {
        const qreal span = qMax(34.0, rect.height() * 0.85);
        QRadialGradient glow(light, span);
        glow.setColorAt(0, translucent(accent, qRound((lightTheme() ? 38 : 58) * intensity)));
        glow.setColorAt(0.5, translucent(accent, qRound(18 * intensity)));
        glow.setColorAt(1, translucent(accent, 0));
        painter.fillPath(path, glow);

        const QColor highlight = lightTheme() ? accent : QColor(Qt::white);
        QRadialGradient edge(light, span * 0.72);
        edge.setColorAt(0, translucent(highlight, qRound(153 * intensity)));
        edge.setColorAt(1, translucent(highlight, 0));
        painter.strokePath(path, QPen(QBrush(edge), 1.2));
    }
    painter.restore();
}

void paintBorderBeam(QPainter &painter, const QRectF &rect, qreal radius,
                     const QColor &accent, qreal rotation, qreal intensity)
{
    painter.save();
    painter.setRenderHint(QPainter::Antialiasing);
    QConicalGradient beam(rect.center(), rotation);
    beam.setColorAt(0, translucent(accent, 0));
    beam.setColorAt(0.31, translucent(accent, 0));
    beam.setColorAt(0.43, translucent(accent, qRound(88 * intensity)));
    beam.setColorAt(0.48, translucent(lightTheme() ? accent : QColor(Qt::white), qRound(118 * intensity)));
    beam.setColorAt(0.55, translucent(accent, 0));
    beam.setColorAt(1, translucent(accent, 0));
    painter.setPen(QPen(QBrush(beam), 1.15));
    painter.setBrush(Qt::NoBrush);
    painter.drawRoundedRect(rect, radius, radius);
    painter.restore();
}

} // namespace app
