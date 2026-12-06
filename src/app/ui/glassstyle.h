#pragma once

#include <QElapsedTimer>
#include <QPointF>
#include <QRectF>
#include <QTimer>

class QColor;
class QPainter;
class QStyle;
class QWidget;

namespace app {

QStyle *createGlassStyle();
void paintSelectionSlider(QPainter &painter, const QRectF &rect, const QColor &fill);

class SliderClock
{
public:
    explicit SliderClock(QWidget *widget);
    void start(int duration);
    void stop();
    qreal progress() const;

private:
    QWidget *m_widget;
    QElapsedTimer m_elapsed;
    QTimer m_timer;
    int m_duration = 0;
};

void paintFrostedSurface(QPainter &painter, const QRectF &rect, qreal radius,
                         const QColor &accent, const QPointF &light, qreal intensity);
void paintBorderBeam(QPainter &painter, const QRectF &rect, qreal radius,
                     const QColor &accent, qreal rotation, qreal intensity = 1.0);

} // namespace app
