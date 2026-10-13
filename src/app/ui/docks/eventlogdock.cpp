// ============================================================================
// eventlogdock.cpp —— 事件日志面板实现
// 所属：src/app/ui/docks（osm_workbench 可执行目标）
//
// 作用：装配 QListView + 自绘委托，并提供右键「清空日志」。
// 思路：委托整格自绘——左侧 7px 级别圆点、中间消息、右侧等宽时刻。委托需要
//       随主题换色，因此 Dock 在 themeChanged 时强制视图重绘。
// 调用：MainWindow 装配到右侧停靠区。
// ============================================================================

#include "eventlogdock.h"

#include "ui/thememanager.h"

#include <QAction>
#include <QListView>
#include <QMenu>
#include <QPainter>
#include <QStyledItemDelegate>

namespace app {

namespace {

// 事件条目委托：级别色点 + 消息 + 时刻。无信号槽，故不需要 Q_OBJECT。
class EventDelegate : public QStyledItemDelegate
{
public:
    explicit EventDelegate(QObject *parent = nullptr)
        : QStyledItemDelegate(parent)
    {
    }

    void paint(QPainter *p, const QStyleOptionViewItem &option,
               const QModelIndex &index) const override
    {
        const Theme &t = ThemeManager::instance().theme();
        p->save();
        p->setRenderHint(QPainter::Antialiasing, true);

        const QRect r = option.rect.adjusted(6, 1, -8, -1);
        if (option.state & QStyle::State_Selected) {
            p->setPen(Qt::NoPen);
            p->setBrush(t.accentSoft);
            p->drawRoundedRect(r, 3, 3);
        }

        const auto kind = static_cast<EventKind>(index.data(EventLogModel::KindRole).toInt());
        QColor dot = t.text3;
        switch (kind) {
        case EventKind::Success:
            dot = t.green;
            break;
        case EventKind::Warning:
            dot = t.yellow;
            break;
        case EventKind::Error:
            dot = t.red;
            break;
        case EventKind::Info:
            break;
        }

        // 级别圆点
        p->setPen(Qt::NoPen);
        p->setBrush(dot);
        p->drawEllipse(QPointF(r.left() + 5.0, r.center().y() + 0.5), 3.5, 3.5);

        // 时刻（等宽，右对齐）
        const QTime time = index.data(EventLogModel::TimeRole).toTime();
        const QString timeText = time.toString(QStringLiteral("HH:mm:ss"));
        QFont timeFont = option.font;
        timeFont.setPointSizeF(qMax(6.0, option.font.pointSizeF() * 0.85));
        p->setFont(timeFont);
        const QFontMetrics timeMetrics(timeFont);
        const int timeWidth = timeMetrics.horizontalAdvance(timeText);
        p->setPen(t.text3);
        p->drawText(QRect(r.right() - timeWidth - 2, r.top(), timeWidth, r.height()),
                    Qt::AlignRight | Qt::AlignVCenter, timeText);

        // 消息（可能与时刻重叠时省略）
        p->setFont(option.font);
        p->setPen((option.state & QStyle::State_Selected) ? t.text0 : t.text1);
        const QRect textRect(r.left() + 16, r.top(), r.width() - 16 - timeWidth - 8, r.height());
        const QString message = index.data(EventLogModel::MessageRole).toString();
        const QFontMetrics fm(option.font);
        p->drawText(textRect, Qt::AlignLeft | Qt::AlignVCenter,
                    fm.elidedText(message, Qt::ElideRight, textRect.width()));

        p->restore();
    }

    QSize sizeHint(const QStyleOptionViewItem &option, const QModelIndex &index) const override
    {
        QSize s = QStyledItemDelegate::sizeHint(option, index);
        s.setHeight(qMax(s.height(), 22));
        return s;
    }
};

} // namespace

EventLogDock::EventLogDock(QWidget *parent)
    : QDockWidget(tr("事件日志"), parent)
    , m_model(new EventLogModel(this))
    , m_view(new QListView(this))
{
    setObjectName(QStringLiteral("EventLogDock"));
    setAllowedAreas(Qt::AllDockWidgetAreas);

    m_view->setModel(m_model);
    m_view->setItemDelegate(new EventDelegate(m_view));
    m_view->setSelectionMode(QAbstractItemView::SingleSelection);
    m_view->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_view->setUniformItemSizes(true);
    m_view->setContextMenuPolicy(Qt::CustomContextMenu);
    m_view->setFrameShape(QFrame::NoFrame);
    m_view->setAlternatingRowColors(false);
    setWidget(m_view);

    connect(m_view, &QWidget::customContextMenuRequested, this, [this](const QPoint &pos) {
        QMenu menu(this);
        QAction *clear = menu.addAction(tr("清空日志"));
        clear->setEnabled(m_model->rowCount() > 0);
        if (menu.exec(m_view->viewport()->mapToGlobal(pos)) == clear)
            clearEvents();
    });

    // 委托自绘不会随全局调色板刷新，主题变化时手动重绘
    connect(&ThemeManager::instance(), &ThemeManager::themeChanged,
            m_view->viewport(), qOverload<>(&QWidget::repaint));

    addEvent(tr("就绪：请打开一个 OSM 文件"), EventKind::Info);
}

void EventLogDock::addEvent(const QString &message, EventKind kind)
{
    m_model->addEvent(message, kind);
}

void EventLogDock::clearEvents()
{
    m_model->clearEvents();
}

} // namespace app
