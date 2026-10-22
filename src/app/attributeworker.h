#pragma once
#include "algo/qa/attributecheck.h"
#include <QObject>
#include <memory>

class AttributeWorker : public QObject
{
    Q_OBJECT
public:
    explicit AttributeWorker(QObject *parent = nullptr);
    void setData(std::shared_ptr<const osm::OsmData> data) { m_data = std::move(data); }
    void setSourceFile(const QString &path) { m_path = path; }
public slots:
    void run();
    void cancel() { m_cancel.store(true, std::memory_order_relaxed); }
signals:
    void progressChanged(int percent);
    void phaseChanged(const QString &phase);
    void finished(std::shared_ptr<osm::qa::AttributeReport> report, double elapsedMs);
    void failed(const QString &message);
private:
    void updateProgress(int percent);
    int m_lastProgress = -1;
    std::shared_ptr<const osm::OsmData> m_data;
    QString m_path;
    std::atomic_bool m_cancel{false};
};
Q_DECLARE_METATYPE(std::shared_ptr<osm::qa::AttributeReport>)
