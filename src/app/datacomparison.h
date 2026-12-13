#pragma once

#include "algo/diff/osmdiff.h"
#include "mapscene.h"

#include <optional>

namespace app {

enum class ComparisonLayer { Added, Removed, Previous, Modified, Shared, Count };

inline constexpr std::array comparisonReasonFlags{
    osm::diff::Reason::Tags, osm::diff::Reason::Coordinates, osm::diff::Reason::References,
    osm::diff::Reason::ReferencedGeometry, osm::diff::Reason::ReferenceAvailability,
    osm::diff::Reason::NestedMemberImpact};

struct ComparisonSide {
    bool present = false;
    bool complete = true;
    osm::Bounds bounds;
    QVector<osm::Tag> tags;
    QVector<qint64> nodeIds;
    QVector<osm::RelationMember> members;
};

struct ComparisonMovement {
    qint64 nodeId;
    QPointF before;
    QPointF after;
    double meters;
};

struct ComparisonDetail {
    ComparisonSide before;
    ComparisonSide after;
    std::optional<ComparisonMovement> movement;
    bool sharedGeometry = false;
};

struct ReferenceChange {
    // Zero-based position. A negative value means no item on that side.
    qsizetype before;
    qsizetype after;
};

QVector<ReferenceChange> comparisonReferenceChanges(const ComparisonDetail &detail, bool matchLocalIds,
                                                    bool *positionOnly = nullptr);
QString comparisonReferenceText(const ComparisonSide &side, qsizetype position);

struct DataComparison {
    QString beforePath;
    QString afterPath;
    osm::diff::Report report;
    osm::Bounds bounds;
    bool differentExtent = false;
    bool matchLocalIds = false;
    qsizetype incompleteGeometry = 0;
    QVector<ComparisonDetail> details;
    std::array<QVector<qsizetype>, comparisonReasonFlags.size()> reasonRows;
    std::array<std::shared_ptr<const MapScene>, size_t(ComparisonLayer::Count)> scenes;
};

using ComparisonProgress = std::function<void(int, const QString &)>;

std::shared_ptr<const DataComparison> compareFiles(const QString &before, const QString &after,
    bool sharedLocalIds, std::atomic_bool &cancel, ComparisonProgress progress = {});

QString comparisonTypeName(osm::diff::ElementType type);
QString comparisonKindName(osm::diff::ChangeKind kind);
QString comparisonReasonName(osm::diff::Reason reason);
QString comparisonReasons(const osm::diff::Change &change);
QString comparisonGeometryState(const ComparisonSide &side);
bool writeComparisonCsv(const QString &path, const DataComparison &comparison, QString &error,
                        const std::atomic_bool *cancel = nullptr);

} // namespace app
