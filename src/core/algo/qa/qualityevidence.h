#pragma once
#include "data/osm/osmdata.h"
#include <QJsonObject>
#include <atomic>

namespace osm::qa {
// Offline, explicitly scoped evidence. Does not silently replace the four rule scores.
QJsonObject evaluateQualityEvidence(const OsmData &data, const QString &manifestPath,
                                   std::atomic_bool *cancel, QString *error,
                                   const QString &region = {}, double toleranceMeters = 0);
QString qualityEvidenceSummary(const QJsonObject &evidence);
}
