#pragma once
#include "algo/qa/attributecheck.h"
#include <QDockWidget>
#include <memory>
class QLabel;
class QComboBox;
class QModelIndex;
class QSortFilterProxyModel;
class QTabWidget;
class QPlainTextEdit;
class QTableView;
class QPushButton;
class QToolButton;
namespace app {
class AttributeResultModel;
class AttributeDock : public QDockWidget
{
    Q_OBJECT
public:
    explicit AttributeDock(QWidget *parent = nullptr);
    void setReport(std::shared_ptr<const osm::qa::AttributeReport> report,
                   const QString &sourceFile, double elapsedMs = 0);
    void showType(osm::qa::AttributeType type);
    void showRunning(const QString &sourceFile);
    void markStale();
    void setWorkflowState(bool busy, bool canCheck);
signals:
    void editFeatureRequested(int type, qint64 id);
    void recheckRequested();
    void issueActivated(double lon, double lat, const QString &label);
    void issuePreviewRequested(double lon, double lat, const QString &label);
    void issuePreviewCleared();
private:
    const osm::qa::AttributeIssue *currentIssue() const;
    void activateRow(int type, const QModelIndex &index, bool zoom);
    void updateFilterCount();
    void updateSelectionActions();
    bool m_busy = false, m_canCheck = false;
    QPushButton *m_edit = nullptr;
    QToolButton *m_locate = nullptr, *m_recheck = nullptr;
    QLabel *m_summary;
    QLabel *m_filterCount;
    QComboBox *m_severity;
    QTabWidget *m_tabs;
    QPlainTextEdit *m_detail = nullptr;
    std::array<AttributeResultModel *, 3> m_models{};
    std::array<QSortFilterProxyModel *, 3> m_filters{};
    std::array<QTableView *, 3> m_views{};
};
}
