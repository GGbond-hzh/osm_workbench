#include "taskprogresswidget.h"
#include "ui/thememanager.h"
#include <QAction>
#include <QHBoxLayout>
#include <QLabel>
#include <QPainter>
#include <QProgressBar>
#include <QResizeEvent>
#include <QTimer>
#include <QToolButton>

namespace app {

class TaskStageLabel final : public QLabel
{
public:
    explicit TaskStageLabel(QWidget *parent) : QLabel(parent) {}
    void setStageText(const QString &text) { m_fullText = text; refreshText(); }
protected:
    void resizeEvent(QResizeEvent *event) override { QLabel::resizeEvent(event); refreshText(); }
private:
    QString m_fullText;
    void refreshText() { setText(fontMetrics().elidedText(m_fullText, Qt::ElideRight, width())); }
};

// The orbit is animated only while the task is active and the widget is visible.
class TaskStatusGlyph final : public QWidget
{
public:
    explicit TaskStatusGlyph(QWidget *parent) : QWidget(parent)
    {
        setFixedSize(24, 24);
        m_timer.setInterval(90);
        connect(&m_timer, &QTimer::timeout, this, [this] { m_angle = (m_angle + 24) % 360; update(); });
        connect(&ThemeManager::instance(), &ThemeManager::themeChanged, this, qOverload<>(&QWidget::update));
    }
    void setState(int state)
    {
        m_state = state;
        if (state == 0 && isVisible()) { if (!m_timer.isActive()) m_timer.start(); }
        else m_timer.stop();
        update();
    }
protected:
    void showEvent(QShowEvent *event) override { QWidget::showEvent(event); setState(m_state); }
    void hideEvent(QHideEvent *event) override { m_timer.stop(); QWidget::hideEvent(event); }
    void paintEvent(QPaintEvent *) override
    {
        const auto &t = ThemeManager::instance().theme();
        QPainter p(this); p.setRenderHint(QPainter::Antialiasing);
        p.setPen(Qt::NoPen); p.setBrush(m_state == 1 ? t.greenSoft : t.accentSoft);
        p.drawEllipse(QRectF(1, 1, 22, 22));
        p.setPen(QPen(m_state == 1 ? t.green : t.accent, 1.8, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        if (m_state == 0) {
            p.translate(12, 12); p.rotate(m_angle);
            p.drawArc(QRectF(-7, -7, 14, 14), 30 * 16, 230 * 16);
            p.setPen(Qt::NoPen); p.setBrush(t.accent); p.drawEllipse(QPointF(6, 3.5), 2, 2);
        } else if (m_state == 1) {
            p.drawPolyline(QPolygonF{QPointF(7, 12), QPointF(10.5, 15.5), QPointF(17, 8.5)});
        } else {
            p.drawLine(QPointF(9, 8), QPointF(9, 16)); p.drawLine(QPointF(15, 8), QPointF(15, 16));
        }
    }
private:
    QTimer m_timer;
    int m_state = 0;
    int m_angle = 0;
};

TaskProgressWidget::TaskProgressWidget(QAction *cancelAction, QWidget *parent) : QFrame(parent)
{
    setObjectName(QStringLiteral("TaskProgressCard"));
    auto *row = new QHBoxLayout(this);
    row->setContentsMargins(10, 6, 10, 6);
    row->setSpacing(8);
    m_glyph = new TaskStatusGlyph(this);
    row->addWidget(m_glyph);
    m_title = new TaskStageLabel(this);
    m_title->setObjectName(QStringLiteral("TaskProgressTitle"));
    m_title->setMinimumWidth(0);
    m_title->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    row->addWidget(m_title, 3);
    m_bar = new QProgressBar(this);
    m_bar->setObjectName(QStringLiteral("TaskProgressBar"));
    m_bar->setRange(0, 100);
    m_bar->setTextVisible(false);
    m_bar->setMinimumWidth(64);
    m_bar->setMaximumWidth(160);
    m_bar->setAccessibleName(tr("当前任务进度"));
    row->addWidget(m_bar, 2);
    m_percent = new QLabel(this);
    m_percent->setObjectName(QStringLiteral("TaskProgressPercent"));
    m_percent->setMinimumWidth(42);
    m_percent->setAlignment(Qt::AlignCenter);
    row->addWidget(m_percent);
    m_detail = new QLabel(this);
    m_detail->setObjectName(QStringLiteral("TaskProgressDetail"));
    row->addWidget(m_detail);
    m_cancel = new QToolButton(this);
    m_cancel->setDefaultAction(cancelAction);
    m_cancel->setToolButtonStyle(Qt::ToolButtonTextOnly);
    m_cancel->setObjectName(QStringLiteral("TaskCancelButton"));
    m_cancel->setText(tr("取消"));
    row->addWidget(m_cancel);
    m_timer = new QTimer(this);
    m_timer->setInterval(1000);
    connect(m_timer, &QTimer::timeout, this, &TaskProgressWidget::updateDetail);
    m_hideTimer = new QTimer(this);
    m_hideTimer->setSingleShot(true);
    connect(m_hideTimer, &QTimer::timeout, this, &QWidget::hide);
    hide();
}

void TaskProgressWidget::updateTitle()
{
    static_cast<TaskStageLabel *>(m_title)->setStageText(m_phase);
    m_title->setToolTip(m_phase);
}

void TaskProgressWidget::resizeEvent(QResizeEvent *event)
{
    QFrame::resizeEvent(event);
    m_detail->setVisible(width() >= 620);
    updateTitle();
}

void TaskProgressWidget::updateDetail()
{
    const qint64 seconds = m_elapsed.isValid() ? m_elapsed.elapsed() / 1000 : 0;
    const QString elapsed = QStringLiteral("%1:%2").arg(seconds / 60).arg(seconds % 60, 2, 10, QLatin1Char('0'));
    m_detail->setText(elapsed);
    setToolTip(m_phase + QLatin1Char('\n') + m_fileName + tr("  ·  已用时 %1").arg(elapsed));
}

void TaskProgressWidget::updateTask(bool busy, int progress, const QString &phase, const QString &fileName)
{
    if (!busy) { m_running = false; m_timer->stop(); m_glyph->setState(2); return; }
    m_hideTimer->stop();
    if (!m_running) { m_elapsed.restart(); m_timer->start(); }
    m_running = true;
    setProperty("outcome", QStringLiteral("running"));
    m_fileName = fileName;
    m_phase = phase.isEmpty() ? tr("正在处理…") : phase;
    updateTitle();
    const int value = qBound(0, progress, 100);
    m_percent->setText(tr("%1%").arg(value));
    m_bar->setValue(value);
    m_cancel->show();
    m_glyph->setState(0);
    updateDetail();
    show();
}

void TaskProgressWidget::finishTask(const QString &message, bool success)
{
    m_running = false;
    m_timer->stop();
    m_phase = message; updateTitle();
    m_cancel->hide();
    m_percent->setText(success ? tr("完成") : tr("已停止"));
    if (success) m_bar->setValue(100);
    setProperty("outcome", success ? QStringLiteral("success") : QStringLiteral("stopped"));
    m_glyph->setState(success ? 1 : 2);
    updateDetail();
    show();
    m_hideTimer->start(success ? 2500 : 5000);
}
}
