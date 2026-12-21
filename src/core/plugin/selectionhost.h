#pragma once
#include <QString>
#include <memory>

namespace osm { class OsmData; }
namespace core::plugin {
// Optional capability. Host stays binary-compatible with existing plugins.
struct SelectionSnapshot {
    QString layerId, path, type;
    qint64 id = 0;
    std::shared_ptr<const osm::OsmData> edits;
};
struct SelectionHost {
    virtual ~SelectionHost() = default;
    virtual SelectionSnapshot currentSelection() const = 0;
};
}
