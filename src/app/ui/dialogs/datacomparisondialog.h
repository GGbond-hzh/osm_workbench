#pragma once

#include "datacomparison.h"

#include <QDialog>

class QCheckBox;
class QComboBox;
class QLabel;
class QLineEdit;
class QPlainTextEdit;
class QProgressBar;
class QPushButton;
class QTableView;
class QTabWidget;
class QThread;

namespace app {

class MapCanvasWidget;
class ComparisonModel;
class ReferenceComparisonModel;

class DataComparisonDialog final : public QDialog {
public:
    explicit DataComparisonDialog(const QStringList &openFiles = {}, QWidget *parent = nullptr);
    ~DataComparisonDialog() override;

    void reject() override;

private:
    void browse(QLineEdit *input);
    void startComparison();
    void exportCsv();
    void startTask(std::function<void()> run, std::function<void()> finished);
    void setBusy(bool busy);
    void updateFilters();
    void updateMap();
    void fitSelectedObject();
    void focusMovement();
    void showDetail(int row, bool locate);
    void selectOnMap();
    void updateActions();

    MapCanvasWidget *m_map;
    ComparisonModel *m_model;
    QLineEdit *m_before;
    QLineEdit *m_after;
    QCheckBox *m_matchLocal;
    QComboBox *m_kind;
    QComboBox *m_type;
    QComboBox *m_reason;
    QLabel *m_summary;
    QLabel *m_status;
    QLabel *m_detail;
    QLabel *m_mapLegend;
    QCheckBox *m_onlySelected;
    QComboBox *m_versionView;
    QPushButton *m_focusMovement;
    QPlainTextEdit *m_oldDetails;
    QPlainTextEdit *m_newDetails;
    QTabWidget *m_detailTabs;
    ReferenceComparisonModel *m_referenceModel;
    QProgressBar *m_progress;
    QLabel *m_progressPercent;
    QPushButton *m_compare;
    QPushButton *m_cancelButton;
    QPushButton *m_export;
    QTableView *m_table;
    QWidget *m_inputs;
    QThread *m_thread = nullptr;
    std::atomic_bool m_cancel{false};
    bool m_closeRequested = false;
    bool m_showMovement = false;
    qsizetype m_selectedChange = -1;
    std::shared_ptr<const DataComparison> m_result;
};

} // namespace app
