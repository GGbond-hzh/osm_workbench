// ============================================================================
// coordinatedock.h —— 坐标转换面板（基准面转换 / Web 墨卡托投影）
// 所属：src/app/ui/docks（osm_workbench 可执行目标）
//
// 作用：把 core::CoordinateTransform 的能力暴露成界面：批量粘贴经纬度、
//       一键取画布光标坐标、结果表格、双击结果在画布定位。
// 思路：转换是纯计算（单点微秒级），不需要后台线程，也不依赖是否已加载
//       数据；面板因此不接 AppController，只由 MainWindow 转发画布光标。
// 调用：MainWindow::buildDocks() 创建；功能目录的两条命令通过
//       actCoordinateTool(tab) 切到对应页。
// ============================================================================

#pragma once

#include <QDockWidget>
#include <QStringList>
#include <QVector>

namespace core {
struct LonLat;
}

class QComboBox;
class QLabel;
class QPlainTextEdit;
class QPushButton;
class QTableWidget;
class QTabWidget;

namespace app {

class CoordinateDock : public QDockWidget
{
    Q_OBJECT
public:
    explicit CoordinateDock(QWidget *parent = nullptr);

    /** 0 = 基准面转换，1 = 投影转换。 */
    void setCurrentTab(int index);

    /** 画布光标的最新经纬度；取画布光标按钮用它填充输入框。 */
    void setCursorPosition(double lon, double lat);

signals:
    /** 双击结果行：把画布定位到该点的经纬度。 */
    void locateRequested(double lon, double lat, const QString &label);

private:
    QWidget *buildDatumTab();
    QWidget *buildProjectionTab();
    void runDatumConversion();
    void runProjectionConversion();
    void fillCursor();
    QVector<core::LonLat> parsePoints(const QString &text, QStringList *problems) const;
    void appendRow(QTableWidget *table, const QStringList &values,
                   const core::LonLat &locate, const QString &label);

    QTabWidget *m_tabs = nullptr;

    // 基准面页
    QComboBox *m_fromDatum = nullptr;
    QComboBox *m_toDatum = nullptr;
    QPlainTextEdit *m_datumInput = nullptr;
    QTableWidget *m_datumTable = nullptr;
    QLabel *m_datumStatus = nullptr;

    // 投影页
    QComboBox *m_direction = nullptr;
    QPlainTextEdit *m_projectionInput = nullptr;
    QTableWidget *m_projectionTable = nullptr;
    QLabel *m_projectionStatus = nullptr;

    bool m_cursorValid = false;
    double m_cursorLon = 0.0;
    double m_cursorLat = 0.0;
};

} // namespace app
