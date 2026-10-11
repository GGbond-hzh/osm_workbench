// ============================================================================
// appcontroller.h —— QML 与 C++ 的唯一桥梁 AppController
// 所属：src/app（osm_workbench 可执行目标）
//
// 作用：对外暴露 QML 需要的全部状态与操作：属性 progress/busy/filePath/
//       statsText/tagModel/fileSizeBytes，可调用方法 setFileUrl/parse/
//       cancel/exportTo，以及解析/导出的完成与失败信号。
// 思路：控制器自身只做调度——解析与导出各交给 QThread 中的 worker 执行，
//       经信号回主线程更新界面状态；Q_PROPERTY 供 QML 绑定，
//       Q_INVOKABLE 供 QML 按钮调用。
// 调用：main.cpp 创建并 setContextProperty("ctrl")；Main.qml 直接使用。
// ============================================================================

#pragma once

#include "model/osmdata.h"

#include <QAbstractListModel>
#include <QObject>
#include <QString>
#include <QUrl>

#include <memory>

QT_BEGIN_NAMESPACE
class QThread;
QT_END_NAMESPACE

class ExportWorker;
class ParseWorker;
class TagCountModel;

// 唯一暴露给 QML 的控制器：QML 只通过 Q_PROPERTY / Q_INVOKABLE 与 C++ 交互，
// ParseWorker 的解析线程由本类管理，与迁移前的 MainWindow 行为保持一致。
class AppController : public QObject
{
    Q_OBJECT
    Q_PROPERTY(int progress READ progress NOTIFY progressChanged)
    Q_PROPERTY(bool busy READ busy NOTIFY busyChanged)
    Q_PROPERTY(QString filePath READ filePath WRITE setFilePath NOTIFY filePathChanged)
    Q_PROPERTY(QString statsText READ statsText NOTIFY statsChanged)
    Q_PROPERTY(QAbstractListModel *tagModel READ tagModel CONSTANT)
    Q_PROPERTY(qint64 fileSizeBytes READ fileSizeBytes NOTIFY filePathChanged)

public:
    explicit AppController(QObject *parent = nullptr);
    ~AppController() override;

    int progress() const { return m_progress; }
    bool busy() const { return m_busy; }
    QString filePath() const { return m_filePath; }
    void setFilePath(const QString &path);
    QString statsText() const { return m_statsText; }
    QAbstractListModel *tagModel() const;
    qint64 fileSizeBytes() const { return m_fileSizeBytes; }

    // QML FileDialog 返回 QUrl；在 C++ 中转换可兼容 Qt Creator 的 QML 运行时。
    Q_INVOKABLE void setFileUrl(const QUrl &url);
    Q_INVOKABLE void parse();
    Q_INVOKABLE void cancel();
    Q_INVOKABLE void clearStatistics();
    // 导出当前文件到目标路径（格式由目标扩展名决定：.osmx / .json）
    Q_INVOKABLE void exportTo(const QUrl &saveUrl);

signals:
    void progressChanged();
    void busyChanged();
    void filePathChanged();
    void statsChanged();
    // 解析成功（QML 用于状态栏提示）；失败时携带错误信息（QML 用于弹窗）
    void parseFinished();
    void parseFailed(const QString &message);
    // 导出成功（QML 状态栏/事件日志）；失败携带错误信息（QML 弹窗）
    void exportFinished(const QString &path, double elapsedMs);
    void exportFailed(const QString &message);

private slots:
    void onProgress(int percent);
    void onParseFinished(std::shared_ptr<osm::OsmData> data, double elapsedMs, qint64 peakMemoryBytes);
    void onParseFailed(const QString &message);
    void onExportFinished(const QString &path, double elapsedMs);
    void onExportFailed(const QString &message);
    void onExportProgress(int percent);

private:
    void finishThread();
    void finishExportThread();

    int m_progress = 0;
    bool m_busy = false;
    QString m_filePath;
    QString m_statsText;
    qint64 m_fileSizeBytes = 0;
    std::shared_ptr<osm::OsmData> m_data;
    TagCountModel *m_tagModel = nullptr;
    QThread *m_thread = nullptr;
    ParseWorker *m_worker = nullptr;
    QThread *m_exportThread = nullptr;
    ExportWorker *m_exportWorker = nullptr;
};


