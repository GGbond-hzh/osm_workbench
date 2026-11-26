// ============================================================================
// reprojectdialog.h —— 「重投影图层」对话框（对应 QGIS 的 Reproject Layer）
// 所属：src/app/ui/dialogs
//
// 作用：让用户先选输入图层与目标坐标系，确认后由控制器在后台生成一张完整的
//       内存图层；写盘是之后单独的「导出图层…」动作，不再把换算和保存绑在
//       一起。
// 思路：选项只有两个——输入与目标。源坐标系不让人选：OSM 图层的 lat/lon
//       规范上恒为 WGS84，控制器按文件自动识别并在下方说明依据；识别不出来
//       就禁用「确定」，不给出会失败的按钮。目标与源相同时同样禁用。
// 调用：MainWindow::actReprojectLayer() 创建并 exec()。
// ============================================================================

#pragma once

#include <QDialog>
#include <QString>
#include <QVector>

class QComboBox;
class QLabel;
class QPushButton;

namespace app {

class ReprojectDialog : public QDialog
{
    Q_OBJECT
public:
    /** 一个候选输入图层：id + 显示名 + 自动识别出的源基准面（-1 = 无法识别）。 */
    struct LayerEntry {
        QString id;
        QString label;
        int sourceDatum = -1;   ///< core::GeoDatum 的值
        QString sourceText;     ///< 识别依据
    };

    explicit ReprojectDialog(QWidget *parent = nullptr);

    void setLayers(const QVector<LayerEntry> &layers);
    /**
     * 预选目标坐标系（0 WGS84 / 1 GCJ02 / 2 BD09 / 3 EPSG:3857）。
     * 工具箱里「坐标转换」与「投影转换」是两个入口，双击后应直接落在
     * 对应的目标上，而不是让用户再选一次。
     */
    void setPreferredTarget(int index);
    /** 下拉里选中的图层；没有图层时为空。 */
    QString selectedLayerId() const;
    /** 0 = 基准面转换，1 = Web 墨卡托投影（EPSG:3857）。 */
    int targetMode() const;
    int fromDatum() const;
    int toDatum() const;

private:
    void updateState();

    QComboBox *m_layerCombo = nullptr;
    QComboBox *m_targetCombo = nullptr;
    QLabel *m_sourceLabel = nullptr;
    QLabel *m_noteLabel = nullptr;
    QPushButton *m_okButton = nullptr;
    QVector<LayerEntry> m_layers;
};

} // namespace app
