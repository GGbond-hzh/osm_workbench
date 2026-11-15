// ============================================================================
// coordinatedock.h —— 坐标转换面板（基准面转换 / Web 墨卡托投影）
// 所属：src/app/ui/docks（osm_workbench 可执行目标）
//
// 作用：把 core::CoordinateTransform 的能力暴露成界面：批量粘贴经纬度、
//       一键取画布光标坐标、结果表格、双击结果在画布定位；另有一栏「整层
//       转换」，把已加载图层的全部节点转换后写成点表 CSV（对应 QGIS 的
//       「重投影图层」，而不是只改标签的 Set CRS）。
// 思路：点表转换是纯计算（单点微秒级），面板自己就算完了；整层转换动辄百万
//       节点，必须走 AppController 的后台任务，面板只发请求、显示进度与结果。
//       面板不持有控制器指针：动作一律交给 MainWindow 转发。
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
class QProgressBar;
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

    /** 整层转换的一条候选图层：给人看的文件名 + 自动识别出的源坐标系。 */
    struct LayerInfo {
        QString id;
        QString label;          ///< 文件名（含工作区修改标记）
        int sourceDatum = -1;   ///< core::GeoDatum 的值；-1 = 不是经纬度，不能转换
        QString sourceText;     ///< 识别依据，显示在「源坐标」一栏
    };

    /** 整层转换的图层下拉：id 存 UserRole，label 是给人看的文件名。 */
    void setLayers(const QVector<LayerInfo> &layers);

    /** 整层转换任务的状态回报（由 MainWindow 从 AppController 转发）。 */
    void setLayerConvertBusy(bool busy);
    void setLayerConvertProgress(int percent);
    void setLayerConvertFinished(const QString &path, qint64 nodes, double elapsedMs,
                                 double minOffsetMeters, double maxOffsetMeters, qint64 clamped,
                                 qint64 peakMemoryBytes, int mode);
    void setLayerConvertFailed(const QString &message);

signals:
    /** 双击结果行：把画布定位到该点的经纬度。 */
    void locateRequested(double lon, double lat, const QString &label);
    /** 整层转换：mode 0 = 基准面（from/to 有效），1 = 投影到 EPSG:3857。 */
    void layerConvertRequested(const QString &layerId, int mode, int fromDatum, int toDatum);
    /** 图层列表可能变了，请 MainWindow 重新灌一遍。 */
    void layersRefreshRequested();

private:
    /** 一页底部的「整层转换」控件组；两页各一套，互不干扰。 */
    struct LayerSection {
        int mode = 0;   ///< 0 = 基准面，1 = 投影
        QComboBox *layerCombo = nullptr;
        QLabel *sourceLabel = nullptr;
        QPushButton *convertButton = nullptr;
        QProgressBar *progress = nullptr;
        QLabel *status = nullptr;
    };

    QWidget *buildDatumTab();
    QWidget *buildProjectionTab();
    QWidget *buildLayerSection(QWidget *parent, LayerSection *section, int mode);
    void refreshLayerCombo(LayerSection *section);
    /** 把下拉里选中图层的识别结果写进 sourceLabel，并据此决定能否转换。 */
    void updateLayerSource(LayerSection *section);
    /** 选中图层的源基准面；-1 表示不是经纬度或没有图层。 */
    int selectedSourceDatum(LayerSection *section) const;
    LayerSection *sectionForMode(int mode);
    void runDatumConversion();
    void runProjectionConversion();
    void fillCursor();
    QVector<core::LonLat> parsePoints(const QString &text, QStringList *problems) const;
    void appendRow(QTableWidget *table, const QStringList &values,
                   const core::LonLat &locate, const QString &label);

    QTabWidget *m_tabs = nullptr;
    QVector<LayerInfo> m_layers;
    LayerSection m_datumSection;
    LayerSection m_projectionSection;
    int m_runningMode = -1;   // -1 = 空闲；0/1 与 LayerSection 对应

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
