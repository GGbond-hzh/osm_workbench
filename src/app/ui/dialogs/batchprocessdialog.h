// ============================================================================
// batchprocessdialog.h —— 多图层批处理选择与进度窗口
// 所属：src/app/ui/dialogs
//
// 作用：选择多个文件图层，配置统一处理流程、目标坐标系、批次报告和可选产物，
//       在后台线程执行并显示逐层结果。
// 调用：MainWindow::actBatchProcess() 创建并 exec()。
// ============================================================================

#pragma once

#include "batchprocessworker.h"

#include <QDialog>
#include <QHash>
#include <QVector>

QT_BEGIN_NAMESPACE
class QCloseEvent;
class QCheckBox;
class QComboBox;
class QLabel;
class QLineEdit;
class QProgressBar;
class QPushButton;
class QTableWidget;
class QTreeWidget;
class QTreeWidgetItem;
QT_END_NAMESPACE

class QThread;

namespace app {

class BatchProcessDialog : public QDialog
{
    Q_OBJECT
public:
    explicit BatchProcessDialog(const QVector<BatchLayerInput> &layers,
                                QWidget *parent = nullptr);
    ~BatchProcessDialog() override;

protected:
    void closeEvent(QCloseEvent *event) override;
    void reject() override;

private:
    void buildUi();
    void updateState();
    void updateSelectionSummary();
    void startProcessing();
    void cancelOrClose();
    void onLayerFinished(const BatchLayerResult &result);
    void onFinished(const std::shared_ptr<BatchProcessResult> &result);
    void onFailed(const QString &message);
    void finishThread();
    void setRunning(bool running);
    void chooseReportPath();
    void chooseOutputDirectory();
    QVector<BatchLayerInput> selectedLayers() const;
    BatchProcessOptions currentOptions() const;

    QVector<BatchLayerInput> m_layers;
    QTreeWidget *m_layerTree = nullptr;
    QLabel *m_selectionSummary = nullptr;
    QCheckBox *m_topology = nullptr;
    QCheckBox *m_attributes = nullptr;
    QCheckBox *m_quality = nullptr;
    QCheckBox *m_clean = nullptr;
    QCheckBox *m_snapUnconfirmed = nullptr;
    QComboBox *m_targetCrs = nullptr;
    QCheckBox *m_writeProcessed = nullptr;
    QComboBox *m_outputFormat = nullptr;
    QLineEdit *m_reportPath = nullptr;
    QLineEdit *m_outputDirectory = nullptr;
    QProgressBar *m_progress = nullptr;
    QLabel *m_stage = nullptr;
    QTableWidget *m_results = nullptr;
    QPushButton *m_start = nullptr;
    QPushButton *m_close = nullptr;

    QThread *m_thread = nullptr;
    BatchProcessWorker *m_worker = nullptr;
    QHash<QString, int> m_resultRows;
    bool m_running = false;
};

} // namespace app
