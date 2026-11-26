// ============================================================================
// coordinatedock.h —— 坐标转换面板（整层重投影）
// 所属：src/app/ui/docks（osm_workbench 可执行目标）
//
// 作用：提供「重投影图层…」入口：打开对话框选输入图层与目标坐标系，生成一张
//       完整的只读内存图层（对应 QGIS 的 Reproject Layer，而不是只改标签的
//       Set CRS）；写盘由图层列表的「导出」另行触发。
// 思路：整层重投影动辄百万节点，必须走 AppController 的后台任务，面板只发
//       请求、显示进度与结果。面板不持有控制器指针：动作一律交给 MainWindow。
// 调用：MainWindow::buildDocks() 创建；功能目录的两条命令都打开这个面板
//       （基准面与投影共用同一个对话框，只是目标坐标系不同）。
// ============================================================================

#pragma once

#include <QDockWidget>

class QLabel;
class QProgressBar;
class QPushButton;

namespace app {

class CoordinateDock : public QDockWidget
{
    Q_OBJECT
public:
    explicit CoordinateDock(QWidget *parent = nullptr);

    /** 重投影任务的状态回报（由 MainWindow 从 AppController 转发）。 */
    void setReprojectBusy(bool busy);
    void setReprojectProgress(int percent);
    /** 结果图层已经加入左侧列表；不写盘。 */
    void setReprojectFinished(const QString &name, qint64 nodes, qint64 ways,
                              double elapsedMs, qint64 peakMemoryBytes);
    void setReprojectFailed(const QString &message);

signals:
    /** 用户点了「重投影图层…」：由 MainWindow 打开对话框并选输入/目标。 */
    void reprojectRequested();

private:
    QWidget *buildReprojectSection(QWidget *parent);

    QPushButton *m_reprojectButton = nullptr;
    QProgressBar *m_reprojectProgress = nullptr;
    QLabel *m_reprojectStatus = nullptr;
};

} // namespace app
