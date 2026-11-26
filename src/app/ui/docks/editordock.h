#pragma once
#include <QDockWidget>
#include <QPointF>
#include "data/osm/element.h"
class AppController;
class QLabel; class QComboBox; class QLineEdit; class QDoubleSpinBox;
class QPlainTextEdit; class QTableWidget; class QPushButton; class QStackedWidget;
namespace app {
class MapCanvasWidget;
class EditorDock : public QDockWidget {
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
signals:
    void recheckRequested();
    void drawRequested(int type, bool area);
    // 面板换了一个要素（读取、新建、结束会话）：主窗口据此刷新复制/剪切等
    // 依赖「当前要素」的动作是否可用
    void featureLoaded();
private:
    void load(int type, qint64 id);
    void setTags(const QVector<osm::Tag> &tags);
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
};
}
