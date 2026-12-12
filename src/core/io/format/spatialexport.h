#pragma once

#include "data/osm/osmdata.h"
#include <atomic>
#include <functional>
#include <memory>
#include <QString>

namespace osm::io {

struct SpatialTarget {
    enum Kind { GeoJson, Spatialite, Postgis } kind = GeoJson;
    QString path, host, database, user, password, schema;
    int port = 5432;
    int srid = 4326;
};

struct SpatialCounts {
    qint64 points = 0, lines = 0, areas = 0, relations = 0, issues = 0;
    QString summary() const;
};

using SpatialProgress = std::function<void(int percent, const QString &phase)>;

// A session publishes all selected layers together. Destruction before finish rolls back.
class SpatialExport {
public:
    SpatialExport(SpatialTarget target, std::atomic_bool *cancel, bool profileRows = false);
    ~SpatialExport();
    void addLayer(const QString &source, const OsmData &data, const QString &crs = QStringLiteral("EPSG:4326"),
                  std::function<void(double)> progress = {});
    void finish(const SpatialProgress &progress = {});
    qint64 rowWriteNanoseconds() const;
    SpatialCounts counts() const;
private:
    struct State;
    std::unique_ptr<State> state;
};

} // namespace osm::io
