// ============================================================================
// guideoverlay.cpp —— 操作引导浮层实现
// 所属：src/app/ui/widgets（osm_workbench 可执行目标）
//
// 作用：绘制半透明遮罩与目标高亮框，维护步骤状态并摆放说明卡片。
// 思路：遮罩铺满宿主窗口；高亮框用主题强调色描边，目标本身仍透过半透明
//       遮罩可见。卡片尽量放在高亮框右侧，空间不足时依次退到左侧、下方、
//       居中。所有坐标都相对宿主窗口，窗口缩放时重新计算。
// 调用：MainWindow::startGuide()。
// ============================================================================

#include "ui/widgets/guideoverlay.h"

#include "ui/thememanager.h"

#include <QCheckBox>
#include <QEvent>
#include <QFont>
#include <QFrame>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QPainter>
#include <QPushButton>
#include <QResizeEvent>
#include <QVBoxLayout>

namespace app {

GuideOverlay::GuideOverlay(QWidget *host, const QVector<GuideStep> &steps, QWidget *parent)
    : QWidget(parent ? parent : host)
    , m_host(host)
    , m_steps(steps)
{
    setObjectName(QStringLiteral("GuideOverlay"));
    setAttribute(Qt::WA_NoSystemBackground);
    setFocusPolicy(Qt::StrongFocus);
    setMouseTracking(false);
    if (m_host) {
        m_host->installEventFilter(this);
        setGeometry(m_host->rect());
    }
    buildCard();
    updateStep();
    show();
    raise();
    setFocus();
}

void GuideOverlay::buildCard()
{
    const Theme &theme = ThemeManager::instance().theme();
    m_card = new QFrame(this);
    m_card->setObjectName(QStringLiteral("GuideCard"));
    m_card->setStyleSheet(
        QStringLiteral("QFrame#GuideCard { background: %1; border: 1px solid %2; "
                       "border-radius: 12px; }")
            .arg(theme.bg2.name(), theme.accent.name()));
    m_card->setFrameShape(QFrame::NoFrame);

    auto *layout = new QVBoxLayout(m_card);
    layout->setContentsMargins(18, 16, 18, 14);
    layout->setSpacing(8);

    m_counter = new QLabel(m_card);
    m_counter->setObjectName(QStringLiteral("GuideCounter"));
    m_counter->setStyleSheet(QStringLiteral("color: %1; font-size: 11px;").arg(theme.text2.name()));

    m_title = new QLabel(m_card);
    m_title->setObjectName(QStringLiteral("GuideTitle"));
    m_title->setWordWrap(true);
    QFont titleFont = m_title->font();
    titleFont.setPointSizeF(titleFont.pointSizeF() + 2.5);
    titleFont.setBold(true);
    m_title->setFont(titleFont);
    m_title->setStyleSheet(QStringLiteral("color: %1;").arg(theme.text0.name()));

    m_body = new QLabel(m_card);
    m_body->setObjectName(QStringLiteral("GuideBody"));
    m_body->setWordWrap(true);
    m_body->setMinimumWidth(320);
    m_body->setMaximumWidth(380);
    m_body->setStyleSheet(QStringLiteral("color: %1; line-height: 150%;").arg(theme.text1.name()));

    m_autoShow = new QCheckBox(tr("以后启动时自动显示"), m_card);
    // 默认只自动播放一次；用户主动勾选才在后续启动继续显示
    m_autoShow->setChecked(false);
    m_autoShow->setStyleSheet(QStringLiteral("color: %1;").arg(theme.text2.name()));

    auto *buttons = new QHBoxLayout;
    buttons->setSpacing(8);
    m_skip = new QPushButton(tr("跳过"), m_card);
    m_skip->setObjectName(QStringLiteral("GuideSkip"));
    m_previous = new QPushButton(tr("上一步"), m_card);
    m_previous->setObjectName(QStringLiteral("GuidePrevious"));
    m_next = new QPushButton(tr("下一步"), m_card);
    m_next->setObjectName(QStringLiteral("GuideNext"));
    m_next->setDefault(true);
    buttons->addWidget(m_skip);
    buttons->addStretch(1);
    buttons->addWidget(m_previous);
    buttons->addWidget(m_next);

    layout->addWidget(m_counter);
    layout->addWidget(m_title);
    layout->addWidget(m_body);
    layout->addWidget(m_autoShow);
    layout->addLayout(buttons);

    connect(m_next, &QPushButton::clicked, this, [this] {
        if (m_index + 1 >= m_steps.size())
            finish();
        else {
            ++m_index;
            updateStep();
        }
    });
    connect(m_previous, &QPushButton::clicked, this, [this] {
        if (m_index > 0) {
            --m_index;
            updateStep();
        }
    });
    connect(m_skip, &QPushButton::clicked, this, [this] { finish(); });

    m_card->adjustSize();
    m_card->resize(m_card->sizeHint());
}

void GuideOverlay::updateStep()
{
    if (m_steps.isEmpty()) {
        finish();
        return;
    }
    const GuideStep &step = m_steps.at(m_index);
    m_counter->setText(tr("操作引导 · 第 %1 / %2 步").arg(m_index + 1).arg(m_steps.size()));
    m_title->setText(step.title);
    m_body->setText(step.body);
    m_previous->setEnabled(m_index > 0);
    m_next->setText(m_index + 1 >= m_steps.size() ? tr("完成") : tr("下一步"));
    m_card->adjustSize();
    m_card->resize(qMin(430, m_card->sizeHint().width()),
                   m_card->sizeHint().height());
    layoutCard();
    update();
}

QRect GuideOverlay::targetRect() const
{
    if (!m_host || m_index < 0 || m_index >= m_steps.size())
        return {};
    QWidget *target = m_steps.at(m_index).target;
    if (!target || !target->isVisible() || target->window() != m_host->window())
        return {};
    const QPoint topLeft = target->mapTo(m_host, QPoint(0, 0));
    QRect rect(topLeft, target->size());
    if (!rect.intersects(m_host->rect()))
        return {};
    return rect.intersected(m_host->rect());
}

void GuideOverlay::layoutCard()
{
    if (!m_card)
        return;
    const QSize card = m_card->size();
    const QRect hostRect = m_host ? m_host->rect() : rect();
    const QRect target = targetRect();
    const int margin = 18;

    if (target.isValid()) {
        int x = target.right() + margin;
        if (x + card.width() > hostRect.width() - margin)
            x = target.left() - card.width() - margin;
        if (x < margin)
            x = qBound(margin, target.center().x() - card.width() / 2,
                       qMax(margin, hostRect.width() - card.width() - margin));

        int y = target.center().y() - card.height() / 2;
        if (y + card.height() > hostRect.height() - margin
            || y < margin) {
            // 右侧放不下时尝试放在目标下方，仍不行就垂直居中
            y = target.bottom() + margin;
            if (y + card.height() > hostRect.height() - margin)
                y = qBound(margin, (hostRect.height() - card.height()) / 2,
                           qMax(margin, hostRect.height() - card.height() - margin));
        }
        m_card->move(x, y);
    } else {
        m_card->move((hostRect.width() - card.width()) / 2,
                     (hostRect.height() - card.height()) / 2);
    }
}

void GuideOverlay::paintEvent(QPaintEvent *)
{
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, true);
    painter.fillRect(rect(), QColor(8, 15, 30, 150));

    const QRect target = targetRect();
    if (!target.isValid())
        return;

    const Theme &theme = ThemeManager::instance().theme();
    QColor glow = theme.accent;
    glow.setAlpha(36);
    painter.setPen(Qt::NoPen);
    painter.setBrush(glow);
    painter.drawRoundedRect(target.adjusted(-6, -6, 6, 6), 9, 9);

    QPen border(theme.accent, 3);
    painter.setPen(border);
    painter.setBrush(Qt::NoBrush);
    painter.drawRoundedRect(target.adjusted(-4, -4, 4, 4), 7, 7);

    // 四角短线，弱化“整块高亮”的压迫感
    const QColor accent = theme.accent;
    painter.setPen(QPen(accent, 2));
    const int len = 10;
    const QRect r = target.adjusted(-6, -6, 6, 6);
    painter.drawLine(r.topLeft(), r.topLeft() + QPoint(len, 0));
    painter.drawLine(r.topLeft(), r.topLeft() + QPoint(0, len));
    painter.drawLine(r.topRight(), r.topRight() - QPoint(len, 0));
    painter.drawLine(r.topRight(), r.topRight() + QPoint(0, len));
    painter.drawLine(r.bottomLeft(), r.bottomLeft() + QPoint(len, 0));
    painter.drawLine(r.bottomLeft(), r.bottomLeft() - QPoint(0, len));
    painter.drawLine(r.bottomRight(), r.bottomRight() - QPoint(len, 0));
    painter.drawLine(r.bottomRight(), r.bottomRight() - QPoint(0, len));
}

void GuideOverlay::resizeEvent(QResizeEvent *event)
{
    QWidget::resizeEvent(event);
    layoutCard();
}

bool GuideOverlay::eventFilter(QObject *watched, QEvent *event)
{
    if (watched == m_host && event->type() == QEvent::Resize) {
        setGeometry(m_host->rect());
        layoutCard();
        update();
    }
    return QWidget::eventFilter(watched, event);
}

void GuideOverlay::keyPressEvent(QKeyEvent *event)
{
    if (event->key() == Qt::Key_Escape) {
        finish();
        return;
    }
    if (event->key() == Qt::Key_Right || event->key() == Qt::Key_Space) {
        if (m_index + 1 >= m_steps.size())
            finish();
        else {
            ++m_index;
            updateStep();
        }
        return;
    }
    if (event->key() == Qt::Key_Left) {
        if (m_index > 0) {
            --m_index;
            updateStep();
        }
        return;
    }
    QWidget::keyPressEvent(event);
}

void GuideOverlay::finish()
{
    if (m_finished)
        return;
    m_finished = true;
    const bool showAgain = m_autoShow && m_autoShow->isChecked();
    hide();
    emit finished(showAgain);
    deleteLater();
}

} // namespace app
