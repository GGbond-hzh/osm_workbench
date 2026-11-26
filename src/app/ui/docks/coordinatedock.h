// ============================================================================
// coordinatedock.h —— 坐标转换面板（整层重投影）
// 所属：src/app/ui/docks（osm_workbench 可执行目标）
//
// 作用：提供两个独立入口：「坐标转换（基准面）…」与「投影转换…」。前者只列
//       地理坐标系（WGS84/CGCS2000/GCJ02/BD09），后者只列投影坐标系
//       （Mercator/UTM/CGCS2000 高斯-克吕格），生成完整的只读内存图层；
//       写盘由图层列表的「导出」另行触发。
// 思路：整层重投影动辄百万节点，必须走 AppController 的后台任务，面板只发
//       请求、显示进度与结果。面板不持有控制器指针：动作一律交给 MainWindow。
// 调用：MainWindow::buildDocks() 创建；工具箱/功能目录的两个工具也打开它。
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
    /** 用户点了坐标工具：0 = 基准面转换，1 = 投影转换。 */
    void reprojectRequested(int kind);

private:
    QWidget *buildReprojectSection(QWidget *parent);

    QPushButton *m_reprojectDatumButton = nullptr;
    QPushButton *m_reprojectProjectionButton = nullptr;
    QProgressBar *m_reprojectProgress = nullptr;
    QLabel *m_reprojectStatus = nullptr;
};

} // namespace app
