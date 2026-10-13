// ============================================================================
// eventlogmodel.h —— 事件日志列表模型
// 所属：src/app/ui/docks（osm_workbench 可执行目标）
//
// 作用：保存最近的界面事件（打开文件、解析完成、导出失败…），供事件日志面板
//       展示。等价替换旧 QML 里的 events 数组 + addEvent() 机制。
// 思路：新事件插入到第 0 行（最新在上），超过上限时裁掉尾部最旧的记录。
//       上限固定为 20 条——这是一个给人看的状态流，不是审计日志。
// 调用：EventLogDock 持有；MainWindow 通过 Dock 的 addEvent() 间接写入。
// ============================================================================

#pragma once

#include <QAbstractListModel>
#include <QString>
#include <QTime>
#include <QVector>

namespace app {

// 事件级别：决定委托绘制的小圆点颜色
enum class EventKind {
    Info,
    Success,
    Warning,
    Error,
};

struct EventEntry {
    QString message;
    QTime time;
    EventKind kind = EventKind::Info;
};

class EventLogModel : public QAbstractListModel
{
    Q_OBJECT
public:
    enum Roles {
        MessageRole = Qt::UserRole + 1,
        TimeRole,
        KindRole,
    };

    static constexpr int kMaxEntries = 20;

    explicit EventLogModel(QObject *parent = nullptr);

    int rowCount(const QModelIndex &parent = QModelIndex()) const override;
    QVariant data(const QModelIndex &index, int role) const override;
    QHash<int, QByteArray> roleNames() const override;

    // 在列表头部插入一条事件；超出上限时移除最旧的一条
    void addEvent(const QString &message, EventKind kind = EventKind::Info);
    void clearEvents();

    const EventEntry &entryAt(int row) const { return m_entries.at(row); }

private:
    QVector<EventEntry> m_entries;
};

} // namespace app
