// ============================================================================
// eventlogdock.h —— 事件日志停靠面板
// 所属：src/app/ui/docks（osm_workbench 可执行目标）
//
// 作用：按时间倒序展示最近的界面事件，每条由「级别色点 + 消息 + 时刻」构成。
// 思路：等价替换旧 QML 的底部消息条——把原来一闪而过的提示改为可回看的列表，
//       这样「解析完成/导出失败」等信息不会被后续提示覆盖掉。
// 调用：MainWindow::addEvent() 转发；各信号处理器写入。
// ============================================================================

#pragma once

#include "ui/docks/eventlogmodel.h"

#include <QDockWidget>

QT_BEGIN_NAMESPACE
class QListView;
QT_END_NAMESPACE

namespace app {

class EventLogDock : public QDockWidget
{
    Q_OBJECT
public:
    explicit EventLogDock(QWidget *parent = nullptr);

    void addEvent(const QString &message, EventKind kind = EventKind::Info);
    void clearEvents();

private:
    EventLogModel *m_model = nullptr;
    QListView *m_view = nullptr;
};

} // namespace app
