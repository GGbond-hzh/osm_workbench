#pragma once

#include "ui/glassstyle.h"

#include <QHash>
#include <QToolBar>

namespace app {

class ComponentToolBar final : public QToolBar
{
public:
    explicit ComponentToolBar(const QString &title, QWidget *parent);
    void addComponent(QAction *action);

protected:
    void paintEvent(QPaintEvent *event) override;

private:
    struct Slide {
        QRectF from;
        QRectF to;

        QRectF at(qreal progress) const;
    };

    void updateSlides();
    qreal easedProgress() const;

    QHash<QAction *, QRectF> m_targets;
    QHash<QAction *, Slide> m_slides;
    SliderClock m_frames;
    bool m_painted = false;
};

} // namespace app
