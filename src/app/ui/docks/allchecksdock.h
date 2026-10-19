#pragma once
#include <QDockWidget>
class QLabel;
class QTableWidget;
class QPushButton;
class AppController;
namespace app {
class AllChecksDock : public QDockWidget
{
    Q_OBJECT
public:
    explicit AllChecksDock(AppController *ctrl, QWidget *parent = nullptr);
    void refresh();
    void updateSummary();
signals:
    void runRequested();
    void detailsRequested(int check);
private:
    AppController *m_ctrl;
    QLabel *m_summary;
    QTableWidget *m_table;
    QPushButton *m_run;
};
}
