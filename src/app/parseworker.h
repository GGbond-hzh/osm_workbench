#pragma once

#include <QObject>
#include <QString>

#include <atomic>
#include <memory>

namespace osm {
class OsmData;
}

class ParseWorker : public QObject
{
    Q_OBJECT
public:
    explicit ParseWorker(QObject *parent = nullptr);

    void setSourceFile(const QString &path);

public slots:
    void run();
    void cancel();

signals:
    void progressChanged(int percent);
    void finished(std::shared_ptr<osm::OsmData> data, double elapsedMs);
    void failed(const QString &message);

private:
    QString m_path;
    std::atomic_bool m_cancel{false};
};
