// ============================================================================
// eventlogmodel.cpp —— 事件日志模型实现
// 所属：src/app/ui/docks（osm_workbench 可执行目标）
//
// 作用：实现头部插入（带裁剪）与角色取值。
// 思路：插入与裁剪都走 beginInsertRows/beginRemoveRows 精确通知，避免整体
//       重置导致列表视图滚动位置被清空。
// 调用：EventLogDock::addEvent() 转发至此。
// ============================================================================

#include "eventlogmodel.h"

namespace app {

EventLogModel::EventLogModel(QObject *parent)
    : QAbstractListModel(parent)
{
}

int EventLogModel::rowCount(const QModelIndex &parent) const
{
    return parent.isValid() ? 0 : m_entries.size();
}

QVariant EventLogModel::data(const QModelIndex &index, int role) const
{
    if (!index.isValid() || index.row() < 0 || index.row() >= m_entries.size())
        return {};
    const EventEntry &e = m_entries.at(index.row());
    switch (role) {
    case Qt::DisplayRole:
    case MessageRole:
        return e.message;
    case TimeRole:
        return e.time;
    case KindRole:
        return int(e.kind);
    default:
        return {};
    }
}

QHash<int, QByteArray> EventLogModel::roleNames() const
{
    return {
        { MessageRole, "message" },
        { TimeRole, "time" },
        { KindRole, "kind" },
    };
}

void EventLogModel::addEvent(const QString &message, EventKind kind)
{
    // 先裁剪尾部，保证插入后总行数不超过上限
    if (m_entries.size() >= kMaxEntries) {
        const int last = m_entries.size() - 1;
        beginRemoveRows(QModelIndex(), last, last);
        m_entries.removeLast();
        endRemoveRows();
    }

    beginInsertRows(QModelIndex(), 0, 0);
    m_entries.prepend(EventEntry{ message, QTime::currentTime(), kind });
    endInsertRows();
}

void EventLogModel::clearEvents()
{
    if (m_entries.isEmpty())
        return;
    beginResetModel();
    m_entries.clear();
    endResetModel();
}

} // namespace app
