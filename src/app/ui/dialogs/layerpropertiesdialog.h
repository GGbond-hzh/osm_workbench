// ============================================================================
// layerpropertiesdialog.h —— 图层属性对话框（符号系统的编辑入口）
// 所属：src/app/ui/dialogs
//
// 作用：把一个图层的「配置」摊开给用户看与改：常规信息、数据源详情、显示设置、
//       符号系统（本对话框的重点）与字段清单。版式沿用 ArcGIS/ArcMap 的图层
//       属性对话框：顶部一排选项卡，符号系统页左侧是「要素 → 单一符号 / 分类」
//       的选择树，右侧是符号预览、样式集、图例与具体参数。
// 思路：
//   · 对话框只持有「待应用的样式副本」，不改任何共享状态；点确定/应用时通过
//     styleApplied() 交出去，由主窗口落到 AppController；
//   · 预览缩略图直接用图层自己的 MapScene 画一张小地图，样式改动即时可见——
//     没有预览的符号设置只能靠猜；
//   · 目标可以是「单一符号」也可以是某一个类别（分类模式），两者共用同一套
//     参数控件，避免出现两份几乎一样的表单。
// 调用：src/app/ui/mainwindow.cpp（图层面板右键「属性…」）。
// 文档：docs/design/layer-styling.md
// ============================================================================

#pragma once

#include "layerstyle.h"
#include "mapscene.h"

#include <QDialog>
#include <QVector>

#include <memory>

QT_BEGIN_NAMESPACE
class QCheckBox;
class QComboBox;
class QDoubleSpinBox;
class QLabel;
class QLineEdit;
class QPushButton;
class QSlider;
class QTableWidget;
class QTreeWidget;
class QToolButton;
class QTabWidget;
QT_END_NAMESPACE

namespace app {

/** 对话框需要的图层信息；由主窗口从 AppController 与工程上下文组装。 */
struct LayerPropertiesInput
{
    QString id;
    QString name;                     ///< 显示名（文件名或 schema.table）
    QString sourceText;               ///< 数据源说明（多行，不含密码）
    QString kindText;                 ///< 「OSM 文件」/「数据库表」等
    QString geometryType;
    QString crsAuthId;
    qint64 featureCount = -1;
    int elements = 7;                 ///< 节点/路径/关系显隐位
    osm::Bounds bounds;
    LayerStyle style;                 ///< 当前样式（未设置过即内置默认）
    std::shared_ptr<const MapScene> scene;  ///< 预览用；可为空
    QStringList fieldNames;           ///< 字段页
    QStringList fieldDetails;         ///< 与 fieldNames 对应的补充说明
    QString databaseText;             ///< 数据源页「数据库」一栏
    bool geographicCrs = true;
    /** 该图层能否执行「重投影为新图层」（目前是已加载的 OSM 文件图层）。 */
    bool canReproject = false;
};

/**
 * 一个符号的小预览块（点/线/面都画一点，保证任何几何类型都能看出样式）。
 * 点击它等同于「改描边颜色」，右键菜单里能改填充与线型。
 */
class SymbolSwatchWidget : public QWidget
{
    Q_OBJECT
public:
    explicit SymbolSwatchWidget(QWidget *parent = nullptr);
    void setSymbol(const StyleSymbol &symbol, bool drawArea, bool drawLine, bool drawPoint);
    const StyleSymbol &symbol() const { return m_symbol; }
    QSize sizeHint() const override { return { 84, 34 }; }

signals:
    void clicked();

protected:
    void paintEvent(QPaintEvent *event) override;
    void mousePressEvent(QMouseEvent *event) override;

private:
    StyleSymbol m_symbol;
    bool m_area = true;
    bool m_line = true;
    bool m_point = true;
};

/** 图层缩略预览：用待应用的样式把图层画成一张小地图。 */
class StylePreviewMapWidget : public QWidget
{
    Q_OBJECT
public:
    explicit StylePreviewMapWidget(QWidget *parent = nullptr);
    void setContent(std::shared_ptr<const MapScene> scene, const LayerStyle &style, bool dark);
    QSize sizeHint() const override { return { 168, 116 }; }

protected:
    void paintEvent(QPaintEvent *event) override;

private:
    std::shared_ptr<const MapScene> m_scene;
    LayerStyle m_style;
    bool m_dark = false;
};

class LayerPropertiesDialog : public QDialog
{
    Q_OBJECT
public:
    LayerPropertiesDialog(LayerPropertiesInput input, bool dark, QWidget *parent = nullptr);

    /** 当前对话框里的样式（确定/应用之前也可以取，供测试断言）。 */
    const LayerStyle &style() const { return m_style; }
    /** 用户在「坐标系」一栏点了重投影，并且对话框已关闭。 */
    bool crsReprojectRequested() const { return m_crsRequested; }
    QString requestedCrs() const { return m_requestedCrs; }

signals:
    /** 用户点了确定或应用：主窗口应把样式落到图层上。 */
    void styleApplied(const app::LayerStyle &style);

private:
    QWidget *buildGeneralPage();
    QWidget *buildSourcePage();
    QWidget *buildDisplayPage();
    QWidget *buildSymbologyPage();
    QWidget *buildFieldsPage();

    void selectMode(SymbolMode mode);
    void applyPreset(int index);
    void setTarget(int category);          // -1 = 单一符号
    void refreshSymbolEditors();
    void refreshCategoryTable();
    void refreshPreview();
    void markCustomized();
    void applyNow();
    /** 当前编辑目标对应的符号（单一符号或某个类别）。 */
    StyleSymbol *currentSymbol();
    void chooseFillColor();
    void chooseStrokeColor();
    void refreshCrsPreview();

    LayerPropertiesInput m_input;
    LayerStyle m_style;
    bool m_dark = false;
    int m_target = -1;  // -1 = 单一符号，否则是类别下标

    QTabWidget *m_tabs = nullptr;
    QTreeWidget *m_modeTree = nullptr;
    QLabel *m_modeHint = nullptr;
    QComboBox *m_preset = nullptr;
    QLabel *m_attribution = nullptr;
    SymbolSwatchWidget *m_swatch = nullptr;
    QToolButton *m_advanced = nullptr;
    QTableWidget *m_categoryTable = nullptr;
    QWidget *m_symbolBox = nullptr;
    QLineEdit *m_legend = nullptr;
    QLineEdit *m_description = nullptr;
    QPushButton *m_fillButton = nullptr;
    QCheckBox *m_fillEnabled = nullptr;
    QPushButton *m_strokeButton = nullptr;
    QDoubleSpinBox *m_width = nullptr;
    QComboBox *m_lineStyle = nullptr;
    QDoubleSpinBox *m_pointSize = nullptr;
    QSlider *m_symbolOpacity = nullptr;
    QSlider *m_layerOpacity = nullptr;
    QDoubleSpinBox *m_minZoom = nullptr;
    QDoubleSpinBox *m_maxZoom = nullptr;
    StylePreviewMapWidget *m_preview = nullptr;
    QPushButton *m_apply = nullptr;
    QComboBox *m_crsCombo = nullptr;
    QLabel *m_crsSample = nullptr;
    QPushButton *m_crsApply = nullptr;
    bool m_crsRequested = false;
    QString m_requestedCrs;
    bool m_refreshing = false;
    /** 用户是否真的改过东西：只是打开看看又点确定，不该把工程标记成未保存。 */
    bool m_changed = false;
};

} // namespace app
