#pragma once

#include <QMainWindow>

#include <memory>

QT_BEGIN_NAMESPACE
namespace Ui {
class MainWindow;
}
QT_END_NAMESPACE

namespace osm {
class OsmData;
}

class ParseWorker;
class QThread;

class MainWindow : public QMainWindow
{
    Q_OBJECT

public:
    explicit MainWindow(QWidget *parent = nullptr);
    ~MainWindow() override;

private slots:
    void onBrowseClicked();
    void onParseClicked();
    void onCancelClicked();
    // [改动] 修改：onParseFinished 新增参数 peakMemoryBytes，接收 ParseWorker 传来的解析内存占用
    void onParseFinished(std::shared_ptr<osm::OsmData> data, double elapsedMs, qint64 peakMemoryBytes);
    void onParseFailed(const QString &message);

private:
    void setUiEnabled(bool enabled);

    Ui::MainWindow *ui;
    QThread *m_thread = nullptr;
    ParseWorker *m_worker = nullptr;
    std::shared_ptr<osm::OsmData> m_data;
};
