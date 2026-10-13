// ============================================================================
// tagcountmodel.cpp —— TagCountModel 实现（列定义、表头与整表替换）
// 所属：src/app（osm_workbench 可执行目标）
//
// 作用：实现 rowCount/columnCount/data/headerData/roleNames/setRows/maxCount。
// 思路：DisplayRole 按列返回标签键或次数；次数列右对齐、键列左对齐，均由
//       TextAlignmentRole 给出，避免在委托里重复处理。setRows() 一次性替换
//       内部列表并发出 reset 通知。
// 调用：由 AppController::onParseFinished 调用 setRows。
// ============================================================================

#include "tagcountmodel.h"

TagCountModel::TagCountModel(QObject *parent)
    : QAbstractTableModel(parent)
{
}

int TagCountModel::rowCount(const QModelIndex &parent) const
{
    return parent.isValid() ? 0 : m_rows.size();
}

int TagCountModel::columnCount(const QModelIndex &parent) const
{
    return parent.isValid() ? 0 : ColumnCount;
}

QVariant TagCountModel::data(const QModelIndex &index, int role) const
{
    if (!index.isValid() || index.row() < 0 || index.row() >= m_rows.size())
        return {};
    const auto &row = m_rows.at(index.row());
    const bool keyColumn = (index.column() == KeyColumn);

    switch (role) {
    case Qt::DisplayRole:
        return keyColumn ? QVariant(row.first) : QVariant(row.second);
    case Qt::TextAlignmentRole:
        return keyColumn ? QVariant(int(Qt::AlignLeft | Qt::AlignVCenter))
                         : QVariant(int(Qt::AlignRight | Qt::AlignVCenter));
    case Qt::ToolTipRole:
        return keyColumn ? QVariant(row.first)
                         : QVariant(tr("该标签键在数据中出现的次数"));
    case KeyRole:
        return row.first;
    case CountRole:
        return row.second;
    default:
        return {};
    }
}

QVariant TagCountModel::headerData(int section, Qt::Orientation orientation, int role) const
{
    if (orientation != Qt::Horizontal || role != Qt::DisplayRole)
        return {};
    switch (section) {
    case KeyColumn:
        return tr("标签键");
    case CountColumn:
        return tr("出现次数");
    default:
        return {};
    }
}

QHash<int, QByteArray> TagCountModel::roleNames() const
{
    return {
        { KeyRole, "key" },
        { CountRole, "count" },
    };
}

void TagCountModel::setRows(const QList<QPair<QString, qint64>> &rows)
{
    beginResetModel();
    m_rows = rows;
    endResetModel();
}

qint64 TagCountModel::maxCount() const
{
    return m_rows.isEmpty() ? 0 : m_rows.first().second;
}
