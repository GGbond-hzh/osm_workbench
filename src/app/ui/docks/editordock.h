#pragma once
#include <QDockWidget>
#include <QPointF>
#include "data/osm/element.h"
#include "ui/widgets/presetbar.h"
class AppController;
class QLabel; class QComboBox; class QLineEdit; class QDoubleSpinBox;
class QPlainTextEdit; class QTableWidget; class QPushButton; class QStackedWidget;
namespace app {
class MapCanvasWidget;
class EditorDock : public QDockWidget, public PresetTarget {
    Q_OBJECT
public:
    EditorDock(AppController *ctrl, MapCanvasWidget *canvas, QWidget *parent = nullptr);
    void openFeature(int type, qint64 id);
    void newFeature(int type, bool area = false, const QVector<QPointF> &coordinates = {});
    void setDraftGeometry(int type, bool area, const QVector<QPointF> &coordinates);
    bool hasPendingChanges() const { return m_dirty; }
    // 面板当前读取的既有要素（不是新建草稿、且属于当前文件图层）。复制/剪切
    // 在没有画布选择时回退到它，和「删除」的处理一致。
    bool currentFeature(int *type, qint64 *id) const;
    bool canLeave();
    void finishSession();
    void deleteCurrentNode();

    // ---- 地物预设 ----
    // 面板只记住「当前地物」，用于新建要素时播种标签；真正的标签写入由
    // PresetBar 经 PresetTarget 接口驱动，避免两条写入路径。
    void setPreset(const preset::Preset *preset) { m_preset = preset; }
    const preset::Preset *preset() const { return m_preset; }
    bool hasFeature() const { return m_hasFeature; }
    int featureKind() const { return m_kind; }
    bool featureIsArea() const { return m_area; }
    /** 属性栏「应用」按钮走这里：与面板按钮同一动作、同一个撤销步。 */
    void applyChanges() { if (m_hasFeature) apply(); }

    // ---- PresetTarget ----
    QVector<osm::Tag> tags() const override;
    void setTags(const QVector<osm::Tag> &tags) override;
    void setTagValue(const QString &key, const QString &value) override;
    bool isNewFeature() const override;

signals:
    void recheckRequested();
    void drawRequested(int type, bool area);
    /** 「新建地物」主按钮：几何由属性栏当前地物决定，主窗口负责新建草稿并把画布
     *  切到对应绘制工具。面板不自己判断几何——那样会多出第二份「地物→几何」规则。 */
    void createRequested();
    /** 按钮右侧小箭头里直接点「点 / 线 / 区域」：绕过「地物→几何」的推断。
     *  没选地物（属性栏是「无」）时按地物推断不出几何，只有这条路能画面。 */
    void createRequestedFor(int kind, bool area);
    // 面板换了一个要素（读取、新建、结束会话）：主窗口据此刷新复制/剪切等
    // 依赖「当前要素」的动作是否可用
    void featureLoaded();
    // 标签表发生了变化（含属性栏写进来的）：主窗口据此刷新属性栏字段值
    void tagsEdited();
private:
    void load(int type, qint64 id);
    void beginNewFeature(int kind, bool area);
    void fillTagTable(const QVector<osm::Tag> &tags);
    void refreshState();
    void updateValidationAction();
    void apply();
    AppController *m_ctrl; MapCanvasWidget *m_canvas;
    QLabel *m_hint; QComboBox *m_type; QLineEdit *m_lookup;
    QDoubleSpinBox *m_lon; QDoubleSpinBox *m_lat;
    QStackedWidget *m_geometry; QComboBox *m_geometryMode;
    QPlainTextEdit *m_refs; QPlainTextEdit *m_coordinates; QTableWidget *m_members;
    QTableWidget *m_tags; QPushButton *m_apply; QPushButton *m_delete; QWidget *m_form;
    double m_originalLon = 0, m_originalLat = 0;
    bool m_coordinateDirty = false;
    int m_kind = 0; qint64 m_id = 0; bool m_area = false;
    bool m_loading = false, m_dirty = false, m_hasFeature = false;
    int m_pendingType = -1; qint64 m_pendingId = 0;
    QString m_formLayer;
    QLabel *m_validationHint = nullptr;
    QPushButton *m_recheck = nullptr;
    const preset::Preset *m_preset = nullptr;   // 指向内置预设表，生命周期贯穿进程
};
}
