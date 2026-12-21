// ============================================================================
// newosmfiledialog.h —— 「新建 OSM 文件（图层）」对话框
// 所属：src/app/ui/dialogs
//
// 作用：点「文件 → 新建 OSM 文件（图层）…」后让用户一次选定三件事：
//       保存路径、坐标参考系（core::crsCatalog 全部条目）、初始编辑范围。
// 思路：OSM 规范规定要素坐标恒为 WGS84 经纬度，因此可选坐标系用于输入/显示
//       初始范围（地理坐标按经纬度度值，投影坐标按米），确认时统一换算为
//       WGS84 范围交给画布与工作区；范围矩形（不是正方形）会原样保留，空白
//       图层因此立刻能显示网格、缩放与绘制。
// 调用：MainWindow::actNewOsmLayer()。
// ============================================================================

#pragma once

#include "data/geometry/CrsCatalog.h"
#include "data/osm/osmdata.h"

#include <QDialog>
#include <QString>

class QComboBox;
class QDoubleSpinBox;
class QGroupBox;
class QLabel;
class QLineEdit;
class QPushButton;

namespace app {

class NewOsmFileDialog : public QDialog
{
    Q_OBJECT
public:
    explicit NewOsmFileDialog(QWidget *parent = nullptr);

    void setDefaultDirectory(const QString &dir);
    // 预填的 WGS84 范围（「恢复默认范围」与坐标换算失败时的回退）。
    void setInitialBounds(const osm::Bounds &bounds);
    // 清除已保存的中心/尺寸便捷设置后选中指定坐标系；找不到时保持当前项。
    void setPreferredCrs(const QString &authId);
    void setCurrentViewBounds(const osm::Bounds &bounds);
    void setFilePath(const QString &path);

    QString filePath() const;
    QString crsAuthId() const;
    // 把当前范围输入换算为 WGS84；失败返回 false 并写 error。
    bool wgs84Bounds(osm::Bounds *out, QString *error = nullptr) const;
    bool inputsValid() const;

    void accept() override;

private:
    const core::CrsSpec *currentCrs() const;
    bool fieldsToWgs84For(const core::CrsSpec *crs, osm::Bounds *out, QString *error) const;
    void rebuildFieldsForCrs(const osm::Bounds &wgs84);
    void onCrsChanged();
    void refreshPreview();
    void updateOkState();
    bool validateInputs(QString *pathError, QString *boundsError) const;
    void browse();
    void useCurrentView();
    void resetDefaults();

    QLineEdit *m_pathEdit = nullptr;
    QLabel *m_pathHint = nullptr;
    QComboBox *m_crsCombo = nullptr;
    QGroupBox *m_rangeGroup = nullptr;
    QLabel *m_westLabel = nullptr;
    QLabel *m_eastLabel = nullptr;
    QLabel *m_southLabel = nullptr;
    QLabel *m_northLabel = nullptr;
    QDoubleSpinBox *m_west = nullptr;
    QDoubleSpinBox *m_east = nullptr;
    QDoubleSpinBox *m_south = nullptr;
    QDoubleSpinBox *m_north = nullptr;
    QLabel *m_preview = nullptr;
    QPushButton *m_useView = nullptr;
    QPushButton *m_reset = nullptr;
    QPushButton *m_ok = nullptr;

    osm::Bounds m_initialBounds;
    osm::Bounds m_currentView;
    bool m_hasCurrentView = false;
    QString m_shownCrsId;   ///< 当前范围输入框数值所对应的坐标系
    QString m_defaultDirectory;
    bool m_updating = false;
};

} // namespace app
