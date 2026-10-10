// ============================================================================
// tagcountmodel.cpp —— TagCountModel 实现（角色定义与整表替换）
// 所属：src/app（osm_workbench 可执行目标）
//
// 作用：实现 rowCount/data/roleNames/setRows。
// 思路：data() 只在两个自定义角色上返回有效值；setRows() 一次性替换内部
//       QList<QPair<QString,qint64>> 并发出 reset 通知。
// 调用：由 AppController::onParseFinished 调用 setRows；QML 经角色名取值。
// ============================================================================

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
