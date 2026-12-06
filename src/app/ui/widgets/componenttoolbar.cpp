#include "componenttoolbar.h"

#include "ui/thememanager.h"

#include <QAction>
#include <QEasingCurve>
#include <QLineF>
#include <QPainter>

namespace app {
namespace {

QRectF collapsed(const QRectF &rect, Qt::Orientation orientation)
{
    if (orientation == Qt::Vertical)
        return QRectF(rect.left(), rect.center().y(), rect.width(), 0);
    return QRectF(rect.center().x(), rect.top(), 0, rect.height());
}

} // namespace

ComponentToolBar::ComponentToolBar(const QString &title, QWidget *parent)
    : QToolBar(title, parent), m_frames(this)
{
    setObjectName(QStringLiteral("ToolBar_components"));
}

void ComponentToolBar::addComponent(QAction *action)
{
    addAction(action);
    if (auto *button = widgetForAction(action))
        button->setProperty("componentSwitch", true);
    connect(action, &QAction::toggled, this, [this] { update(); });
}

QRectF ComponentToolBar::Slide::at(qreal progress) const
{
    return QRectF(from.topLeft() + (to.topLeft() - from.topLeft()) * progress,
                  from.size() + (to.size() - from.size()) * progress);
}

qreal ComponentToolBar::easedProgress() const
{
    return QEasingCurve(QEasingCurve::InOutCubic).valueForProgress(m_frames.progress());
}

void ComponentToolBar::updateSlides()
{
    QHash<QAction *, QRectF> targets;
    for (auto *action : actions()) {
        const auto *button = widgetForAction(action);
        if (action->isChecked() && button && button->isVisibleTo(this))
            targets.insert(action, QRectF(button->geometry()).adjusted(1, 0, -1, -1));
    }
    if (targets == m_targets)
        return;

    const qreal progress = easedProgress();
    QHash<QAction *, QRectF> outgoing;
    for (auto it = m_slides.cbegin(); it != m_slides.cend(); ++it) {
        if (!targets.contains(it.key()) && !it->at(progress).isEmpty())
            outgoing.insert(it.key(), it->at(progress));
    }
    // A dock tab change can turn one action off and another on in the same
    // event. Move that slider between them while keeping other checked docks.
    QHash<QAction *, Slide> slides;
    const auto orderedActions = actions();
    for (auto *action : orderedActions) {
        auto target = targets.constFind(action);
        if (target == targets.cend())
            continue;
        QRectF from = collapsed(*target, orientation());
        auto existing = m_slides.constFind(action);
        if (existing != m_slides.cend() && !existing->at(progress).isEmpty()) {
            from = existing->at(progress);
        } else if (!m_targets.contains(action) && !outgoing.isEmpty()) {
            auto nearest = outgoing.cbegin();
            for (auto it = outgoing.cbegin(); it != outgoing.cend(); ++it) {
                if (QLineF(it->center(), target->center()).length()
                    < QLineF(nearest->center(), target->center()).length())
                    nearest = it;
            }
            from = *nearest;
            outgoing.remove(nearest.key());
        }
        slides.insert(action, {from, *target});
    }
    for (auto it = outgoing.cbegin(); it != outgoing.cend(); ++it)
        slides.insert(it.key(), {*it, collapsed(*it, orientation())});
    m_targets = std::move(targets);
    m_slides = std::move(slides);
    if (m_painted)
        m_frames.start(300);
}

void ComponentToolBar::paintEvent(QPaintEvent *event)
{
    QToolBar::paintEvent(event);
    updateSlides();
    m_painted = true;
    QPainter painter(this);
    const auto &theme = ThemeManager::instance();
    const QColor fill = theme.mode() == ThemeMode::Light ? QColor(250, 252, 255) : theme.theme().bg4;
    const qreal progress = easedProgress();
    for (const auto &slide : std::as_const(m_slides))
        paintSelectionSlider(painter, slide.at(progress), fill);
}

} // namespace app
