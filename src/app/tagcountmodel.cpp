#include "tagcountmodel.h"

TagCountModel::TagCountModel(QObject *parent)
    : QAbstractListModel(parent)
{
}

int TagCountModel::rowCount(const QModelIndex &parent) const
{
    return parent.isValid() ? 0 : m_rows.size();
}

QVariant TagCountModel::data(const QModelIndex &index, int role) const
{
    if (!index.isValid() || index.row() < 0 || index.row() >= m_rows.size())
        return {};
    const auto &row = m_rows.at(index.row());
    switch (role) {
    case KeyRole:
        return row.first;
    case CountRole:
        return row.second;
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
