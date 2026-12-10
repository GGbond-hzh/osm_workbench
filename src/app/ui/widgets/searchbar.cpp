#include "searchbar.h"

#include <QEvent>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QToolButton>

namespace app {
namespace {

constexpr int kEdgeMargin = 16; // 与画布上边缘、右边缘的距离
constexpr int kInputWidth = 232;
constexpr int kNavSize = 22;

QToolButton *makeNavButton(QWidget *parent, const QString &text, const QString &objectName,
                           const QString &toolTip)
{
    auto *button = new QToolButton(parent);
    button->setObjectName(objectName);
    button->setText(text);
    button->setToolTip(toolTip);
    button->setAutoRaise(true);
    button->setFixedSize(kNavSize, kNavSize);
    return button;
}

} // namespace

SearchBar::SearchBar(QWidget *host)
    : QFrame(host), m_host(host)
{
    setObjectName(QStringLiteral("FeatureFindBar"));
    setFrameShape(QFrame::NoFrame);
    setAutoFillBackground(true);

    auto *layout = new QHBoxLayout(this);
    layout->setContentsMargins(8, 5, 6, 5);
    layout->setSpacing(4);

    m_input = new QLineEdit(this);
    m_input->setObjectName(QStringLiteral("FindInput"));
    m_input->setFixedWidth(kInputWidth);
    m_input->setPlaceholderText(tr("名称 / ID / 键=值"));
    m_input->setClearButtonEnabled(true);
    m_input->setToolTip(tr("名称按包含匹配（不区分大小写）；纯数字按 ID；amenity=school 按标签键值。"));
    layout->addWidget(m_input);

    // 「查找」按钮：需求是「输入名称点击查找」，只给回车不够直观。
    // 回车与按钮走同一个信号，避免两条发起路径日后规则不一致。
    m_go = new QToolButton(this);
    m_go->setObjectName(QStringLiteral("FindGo"));
    m_go->setText(tr("查找"));
    m_go->setToolTip(tr("查找并缩放到命中的地物（回车同效）"));
    m_go->setAutoRaise(true);
    m_go->setFixedHeight(kNavSize);
    layout->addWidget(m_go);

    m_prev = makeNavButton(this, QStringLiteral("\u25B2"), QStringLiteral("FindPrev"),
                           tr("上一条（循环到最后一条）"));
    m_next = makeNavButton(this, QStringLiteral("\u25BC"), QStringLiteral("FindNext"),
                           tr("下一条（循环回第一条）"));
    m_close = makeNavButton(this, QStringLiteral("\u00D7"), QStringLiteral("FindClose"),
                            tr("关闭查找栏（Esc）"));
    m_close->setFixedSize(24, kNavSize);

    m_status = new QLabel(this);
    m_status->setObjectName(QStringLiteral("FindStatus"));
    m_status->setMinimumWidth(46);
    m_status->setAlignment(Qt::AlignCenter);
    m_status->setTextFormat(Qt::PlainText);

    layout->addWidget(m_prev);
    layout->addWidget(m_next);
    layout->addWidget(m_status);
    layout->addWidget(m_close);

    m_prev->setEnabled(false);
    m_next->setEnabled(false);

    connect(m_input, &QLineEdit::returnPressed, this,
            [this] { emit searchRequested(m_input->text()); });
    connect(m_go, &QToolButton::clicked, this,
            [this] { emit searchRequested(m_input->text()); });
    connect(m_prev, &QToolButton::clicked, this, [this] { emit navigateRequested(-1); });
    connect(m_next, &QToolButton::clicked, this, [this] { emit navigateRequested(1); });
    connect(m_close, &QToolButton::clicked, this, &SearchBar::dismiss);

    // Esc 可能落在输入框上：QLineEdit 自己不处理 Esc，事件过滤在这里统一收口，
    // 否则「输入框有焦点时按 Esc 没反应」会让人以为卡住了。
    if (m_host) {
        m_host->installEventFilter(this);
        m_input->installEventFilter(this);
    }

    hide();
}

QString SearchBar::query() const
{
    return m_input ? m_input->text() : QString();
}

void SearchBar::showBar()
{
    reposition();
    show();
    raise();
    m_input->setFocus(Qt::ShortcutFocusReason);
    m_input->selectAll();
}

void SearchBar::dismiss()
{
    if (!isVisible())
        return;
    hide();
    emit closed();
}

void SearchBar::setResultInfo(int index, int total, const QString &note)
{
    m_index = index;
    m_total = total;
    const bool navigable = total > 1;
    m_prev->setEnabled(navigable);
    m_next->setEnabled(navigable);

    QString text;
    if (total > 0)
        text = QStringLiteral("%1/%2").arg(qBound(1, index + 1, total)).arg(total);
    if (!note.isEmpty())
        text = text.isEmpty() ? note : QStringLiteral("%1 · %2").arg(text, note);
    m_status->setText(text);
    reposition();
}

void SearchBar::setMessage(const QString &text)
{
    m_index = -1;
    m_total = 0;
    m_prev->setEnabled(false);
    m_next->setEnabled(false);
    m_status->setText(text);
    reposition();
}

void SearchBar::reposition()
{
    if (!m_host)
        return;
    adjustSize();
    const int x = qMax(kEdgeMargin, m_host->width() - width() - kEdgeMargin);
    move(x, kEdgeMargin);
}

bool SearchBar::eventFilter(QObject *watched, QEvent *event)
{
    if (watched == m_input && event->type() == QEvent::KeyPress) {
        auto *keyEvent = static_cast<QKeyEvent *>(event);
        if (keyEvent->key() == Qt::Key_Escape) {
            dismiss();
            return true;
        }
    }
    if (watched == m_host
        && (event->type() == QEvent::Resize || event->type() == QEvent::Show) && isVisible()) {
        reposition();
    }
    return QFrame::eventFilter(watched, event);
}

void SearchBar::keyPressEvent(QKeyEvent *event)
{
    if (event->key() == Qt::Key_Escape) {
        dismiss();
        return;
    }
    QFrame::keyPressEvent(event);
}

} // namespace app
