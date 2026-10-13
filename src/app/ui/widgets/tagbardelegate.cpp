// ============================================================================
// tagbardelegate.cpp —— 条形委托实现
// 所属：src/app/ui/widgets（osm_workbench 可执行目标）
//
// 作用：绘制单元格背景（含选中态）、比例条与右对齐的计数文本。
// 思路：整格自绘，不调用基类 paint()，避免默认绘制把条形盖住；选中态只用
//       accentSoft 铺底而不改变文字色，保证与全局 QSS 的选中观感一致。
// 调用：由 QTableView 在绘制 CountColumn 时回调。
// ============================================================================

#include "tagbardelegate.h"

#include "tagcountmodel.h"
#include "ui/thememanager.h"

#include <QApplication>
#include <QFontMetrics>
#include <QLocale>
#include <QPainter>

namespace app {

namespace {
constexpr int kBarInset = 3;   // 条形相对单元格的内缩
constexpr int kTextInset = 8;  // 数字与单元格右边缘的距离
} // namespace

TagBarDelegate::TagBarDelegate(TagCountModel *model, QObject *parent)
    : QStyledItemDelegate(parent)
    , m_model(model)
{
}

QSize TagBarDelegate::sizeHint(const QStyleOptionViewItem &option, const QModelIndex &index) const
{
    QSize s = QStyledItemDelegate::sizeHint(option, index);
    s.setHeight(qMax(s.height(), 22));
    return s;
}

void TagBarDelegate::paint(QPainter *painter, const QStyleOptionViewItem &option,
                           const QModelIndex &index) const
{
    const Theme &t = ThemeManager::instance().theme();

    painter->save();
    painter->setRenderHint(QPainter::Antialiasing, true);

    const QRect r = option.rect.adjusted(2, 1, -2, -1);
    const bool selected = option.state & QStyle::State_Selected;
    if (selected) {
        painter->setPen(Qt::NoPen);
        painter->setBrush(t.accentSoft);
        painter->drawRoundedRect(r, 3, 3);
    }

    // 比例条：长度按最大值归一
    const qint64 value = index.data(TagCountModel::CountRole).toLongLong();
    const qint64 maxValue = m_model ? m_model->maxCount() : 0;
    if (maxValue > 0 && value > 0) {
        const double ratio = double(value) / double(maxValue);
        const int barWidth = qMax(2, int((r.width() - kBarInset * 2) * ratio));
        QColor color = t.accent;
        switch (index.row() % 3) {
        case 1:
            color = t.blue;
            break;
        case 2:
            color = t.green;
            break;
        default:
            break;
        }
        color.setAlpha(selected ? 96 : 72);
        painter->setPen(Qt::NoPen);
        painter->setBrush(color);
        painter->drawRoundedRect(QRect(r.left() + kBarInset, r.top() + kBarInset,
                                       barWidth, r.height() - kBarInset * 2),
                                 3, 3);
    }

    // 计数文本（千分位，右对齐）
    QFont f = option.font;
    QFontMetrics fm(f);
    const QString text = QLocale().toString(value);
    painter->setFont(f);
    painter->setPen(selected ? t.text0 : t.text1);
    painter->drawText(QRect(r.left(), r.top(), r.width() - kTextInset, r.height()),
                      Qt::AlignRight | Qt::AlignVCenter, text);

    painter->restore();
}

} // namespace app
