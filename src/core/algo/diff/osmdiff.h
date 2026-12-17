#pragma once

#include "data/osm/osmdata.h"

#include <QFlags>
#include <atomic>
#include <functional>

namespace osm::diff {

using ElementType = RelationMember::Type;

enum class ChangeKind { Added, Removed, Modified };
enum class Reason {
    Tags = 0x01,
    Coordinates = 0x02,
    References = 0x04,
    ReferencedGeometry = 0x08,
    ReferenceAvailability = 0x10,
    NestedMemberImpact = 0x20
};
Q_DECLARE_FLAGS(Reasons, Reason)

struct Change {
    ElementType type;
    qint64 id;
    ChangeKind kind;
    Reasons reasons;

    bool directlyModified() const;
};

struct Report {
    QVector<Change> changes;
    qsizetype added = 0;
    qsizetype removed = 0;
    qsizetype modified = 0;
    qsizetype directlyModified = 0;
    qsizetype affectedOnly = 0;
    QString error;
    bool cancelled = false;

    bool ok() const { return error.isEmpty() && !cancelled; }
};

bool samePosition(const Node &a, const Node &b);

// Both models are complete WGS84 snapshots. Match local negative IDs only
// when their editing history is shared.
Report compare(const OsmData &before, const OsmData &after, bool matchLocalIds = false,
               const std::atomic_bool *cancel = nullptr, std::function<void(double)> progress = {});

} // namespace osm::diff

Q_DECLARE_OPERATORS_FOR_FLAGS(osm::diff::Reasons)
