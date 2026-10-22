#pragma once
#include "data/osm/osmdata.h"
#include <atomic>
#include <functional>
#include <memory>

namespace osm::io {
// One immutable, fingerprint-checked source snapshot, shared by analysis workers.
// Disposal runs off the GUI thread; opening/reloading another file replaces it.
void discardParsedData(const QString &path = {});
bool retainParsedData(const QString &path, std::shared_ptr<const OsmData> data);
std::shared_ptr<const OsmData> cachedParsedData(const QString &path);
std::shared_ptr<const OsmData> loadAnalysisData(const QString &path, QString *error,
    std::function<void(double)> progress = {}, std::atomic_bool *cancel = nullptr,
    std::function<void(const QString &)> phase = {}, bool *reused = nullptr);
}
