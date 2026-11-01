#pragma once
#include "algo/qa/topologycheck.h"
#include "algo/qa/attributecheck.h"
#include "algo/qa/qualityscore.h"
#include <QObject>
#include <memory>

struct AllChecksResult {
    std::shared_ptr<osm::qa::TopologyReport> topology;
    std::shared_ptr<osm::qa::AttributeReport> attributes;
    osm::qa::QualityReport quality;
    double topologyMs = 0, attributesMs = 0, totalMs = 0;
};
class AllChecksWorker : public QObject
{
    Q_OBJECT
public:
    explicit AllChecksWorker(QObject *parent = nullptr);
    void setData(std::shared_ptr<const osm::OsmData> data) { m_data = std::move(data); }
    void setSourceFile(const QString &path) { m_path = path; }
    void setQualityOptions(const osm::qa::QualityOptions &options) { m_qualityOptions = options; }
    void setExisting(std::shared_ptr<osm::qa::TopologyReport> topology,
                     std::shared_ptr<osm::qa::AttributeReport> attributes) {
        m_topology = std::move(topology); m_attributes = std::move(attributes);
    }
public slots:
    void run();
    void cancel() { m_cancel.store(true, std::memory_order_relaxed); }
signals:
    void progressChanged(int value);
    void phaseChanged(const QString &phase);
    void finished(std::shared_ptr<AllChecksResult> result);
    void failed(const QString &message);
private:
    std::shared_ptr<const osm::OsmData> m_data;
    QString m_path;
    osm::qa::QualityOptions m_qualityOptions;
    std::shared_ptr<osm::qa::TopologyReport> m_topology;
    std::shared_ptr<osm::qa::AttributeReport> m_attributes;
    std::atomic_bool m_cancel{false};
};
Q_DECLARE_METATYPE(std::shared_ptr<AllChecksResult>)
