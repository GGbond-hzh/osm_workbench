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
    bool canLeave();
    void finishSession();
    void deleteCurrentNode();
signals:
    void drawRequested(int type, bool area);
private:
    void load(int type, qint64 id);
    void setTags(const QVector<osm::Tag> &tags);
    void refreshState();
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
};
}
