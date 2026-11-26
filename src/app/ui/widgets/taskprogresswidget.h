#pragma once
#include <QFrame>
#include <QElapsedTimer>

QT_BEGIN_NAMESPACE
class QAction;
class QLabel;
class QProgressBar;
class QToolButton;
class QTimer;
QT_END_NAMESPACE

namespace app {
class TaskStatusGlyph;
class TaskProgressWidget : public QFrame
{
    Q_OBJECT
public:
    explicit TaskProgressWidget(QAction *cancelAction, QWidget *parent = nullptr);
    void updateTask(bool busy, int progress, const QString &phase, const QString &fileName);
    void finishTask(const QString &message, bool success);

protected:
    void resizeEvent(QResizeEvent *event) override;

private:
    TaskStatusGlyph *m_glyph = nullptr;
    QLabel *m_title = nullptr;
    QLabel *m_detail = nullptr;
    QLabel *m_percent = nullptr;
    QProgressBar *m_bar = nullptr;
    QToolButton *m_cancel = nullptr;
    QTimer *m_timer = nullptr;
    QTimer *m_hideTimer = nullptr;
    QElapsedTimer m_elapsed;
    QString m_fileName;
    QString m_phase;
    bool m_running = false;
    void updateDetail();
    void updateTitle();
};
}
