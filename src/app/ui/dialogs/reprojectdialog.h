// ============================================================================
// reprojectdialog.h —— 「重投影图层」对话框（对应 QGIS 的 Reproject Layer）
// 所属：src/app/ui/dialogs
//
// 作用：让用户先选输入图层与目标坐标系，确认后由控制器在后台生成一张完整的
//       内存图层；写盘是之后单独的「导出图层…」动作，不再把换算和保存绑在
//       一起。
// 思路：工具箱把「坐标转换（基准面）」与「投影转换」当成两个工具，因此对话框
//       带一个 Tool 参数：基准面工具只列地理坐标系（WGS84 / CGCS2000 / GCJ02 /
//       BD09），投影工具只列投影坐标系（Web/World Mercator、UTM、CGCS2000
//       高斯-克吕格，按 WGS 84 / CGCS2000 分组折叠）。源坐标系不让人选：
//       OSM 图层的 lat/lon 恒为 WGS84。
// 调用：MainWindow::actReprojectLayer() 创建并 exec()。
// ============================================================================

#pragma once

#include <QDialog>
#include <QString>
#include <QVector>

class QComboBox;
class QLabel;
class QTreeWidget;
class QPushButton;

namespace app {

class ReprojectDialog : public QDialog
{
    Q_OBJECT
public:
    /** 工具箱里的两个坐标工具：基准面转换 / 投影转换。 */
    enum class Tool {
        DatumConversion,   ///< WGS84 / CGCS2000 / GCJ02 / BD09 之间的互转
        Projection,        ///< 经纬度 → 投影平面坐标（米）
    };

    /** 一个候选输入图层：id + 显示名 + 自动识别出的源基准面（-1 = 无法识别）。 */
    struct LayerEntry {
        QString id;
        QString label;
        int sourceDatum = -1;   ///< core::GeoDatum 的值
        QString sourceText;     ///< 识别依据
    };

    explicit ReprojectDialog(Tool tool, QWidget *parent = nullptr);

    void setLayers(const QVector<LayerEntry> &layers);
    /** 预选目标坐标系（core::crsCatalog 的 authId）；找不到时保持当前项。 */
    void setPreferredTarget(const QString &authId);
    /** 列表中选中的图层；没有图层时为空。 */
    QString selectedLayerId() const;
    /** 树中选中的目标坐标系 authId；选中分组时为空。 */
    QString targetCrsId() const;

private:
    void updateState();

    Tool m_tool = Tool::DatumConversion;
    QComboBox *m_layerCombo = nullptr;
    QTreeWidget *m_targetTree = nullptr;
    QLabel *m_sourceLabel = nullptr;
    QLabel *m_noteLabel = nullptr;
    QPushButton *m_okButton = nullptr;
    QVector<LayerEntry> m_layers;
};

} // namespace app
