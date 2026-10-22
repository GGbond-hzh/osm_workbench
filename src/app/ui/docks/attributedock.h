#pragma once
#include "algo/qa/attributecheck.h"
#include <QDockWidget>
#include <memory>
class QLabel;
class QTabWidget;
class QPlainTextEdit;
class QTableView;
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
signals:
    void editFeatureRequested(int type, qint64 id);
    void issueActivated(double lon, double lat, const QString &label);
private:
    QLabel *m_summary;
    QTabWidget *m_tabs;
    QPlainTextEdit *m_detail;
    std::array<AttributeResultModel *, 3> m_models{};
    std::array<QTableView *, 3> m_views{};
};
}
