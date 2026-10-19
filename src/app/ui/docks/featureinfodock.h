#pragma once
#include <QDockWidget>

class QLabel;
class QTreeWidget;
class QTableWidget;
namespace app {
class MapCanvasWidget;
class FeatureInfoDock : public QDockWidget
{
    Q_OBJECT
public:
    explicit FeatureInfoDock(MapCanvasWidget *canvas, QWidget *parent = nullptr);
    void setAutoRaiseEnabled(bool enabled) { m_autoRaise = enabled; }
private:
    bool m_autoRaise = true;
    void refresh();
    MapCanvasWidget *m_canvas;
    QLabel *m_hint;
    QTreeWidget *m_hits;
    QTableWidget *m_details;
    bool m_refreshPending = false;
};
}
