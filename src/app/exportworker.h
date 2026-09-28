#pragma once

#include <QObject>
#include <QString>

#include <atomic>

// 导出工作对象：在后台线程全量解析源文件，并导出为 .osmx 或 .json。
// 与 ParseWorker 的区别：不做 summaryOnly——导出需要完整要素数据。
// 生命周期：由 AppController 经 moveToThread 使用；测试中可直接同步调用 run()。
class ExportWorker : public QObject
{
    Q_OBJECT
public:
    explicit ExportWorker(QObject *parent = nullptr);

    void setSourceFile(const QString &path);
    void setOutputFile(const QString &path);

public slots:
    void run();
    void cancel();

signals:
    void progressChanged(int percent);
    void exportFinished(const QString &outputPath, double elapsedMs);
    void exportFailed(const QString &message);

private:
    QString m_sourcePath;
    QString m_outputPath;
    std::atomic_bool m_cancel{false};
};
