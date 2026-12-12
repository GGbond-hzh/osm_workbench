// ============================================================================
// guideoverlay.h —— 首次启动的分步操作引导浮层
// 所属：src/app/ui/widgets（osm_workbench 可执行目标）
//
// 作用：在窗口上方铺一层半透明遮罩，按步骤高亮工具栏按钮/停靠面板，并在旁边
//       显示说明卡片与「上一步 / 下一步 / 跳过」按钮。
// 思路：作为主窗口的子控件而不是独立顶层窗口，避免任务栏多一个窗口、也避免
//       窗口移动时引导跟不上；目标控件用 mapTo(host) 换算成遮罩内坐标。
//       目标被隐藏（例如某个停靠面板未打开）时自动退化为屏幕居中的卡片。
// 调用：MainWindow 首次显示时自动创建；「帮助 → 操作引导」可随时重播。
// ============================================================================

#pragma once

#include <QVector>
#include <QWidget>

QT_BEGIN_NAMESPACE
class QCheckBox;
class QFrame;
class QLabel;
class QPushButton;
QT_END_NAMESPACE

namespace app {

struct GuideStep
{
    QString title;
    QString body;
    QWidget *target = nullptr; // 为空或隐藏时卡片居中显示
};

class GuideOverlay : public QWidget
{
    Q_OBJECT
public:
    GuideOverlay(QWidget *host, const QVector<GuideStep> &steps, QWidget *parent = nullptr);

signals:
    // showAgain = 用户是否勾选“以后启动时自动显示”
    void finished(bool showAgain);

protected:
    void paintEvent(QPaintEvent *event) override;
    void resizeEvent(QResizeEvent *event) override;
    void keyPressEvent(QKeyEvent *event) override;
    bool eventFilter(QObject *watched, QEvent *event) override;

private:
    void buildCard();
    void updateStep();
    void layoutCard();
    void finish();
    QRect targetRect() const;

    QWidget *m_host = nullptr;
    QVector<GuideStep> m_steps;
    int m_index = 0;

    QFrame *m_card = nullptr;
    QLabel *m_counter = nullptr;
    QLabel *m_title = nullptr;
    QLabel *m_body = nullptr;
    QPushButton *m_previous = nullptr;
    QPushButton *m_next = nullptr;
    QPushButton *m_skip = nullptr;
    QCheckBox *m_autoShow = nullptr;
    bool m_finished = false;
};

} // namespace app
