#pragma once

#include <QToolButton>
#include <QVariantAnimation>

class QAction;
class QFrame;
class QParallelAnimationGroup;

namespace app {

class ToolboxLauncher final : public QToolButton
{
    Q_OBJECT

public:
    explicit ToolboxLauncher(QAction *toolbox, const QList<QAction *> &commands, QWidget *parent);

protected:
    bool eventFilter(QObject *watched, QEvent *event) override;

private:
    void openPopup();
    void updateIcon(qreal angle);

    QFrame *m_popup;
    QParallelAnimationGroup *m_reveal;
    QList<QToolButton *> m_entries;
    QVariantAnimation m_rotation;
};

} // namespace app
