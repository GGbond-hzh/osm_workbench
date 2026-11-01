#pragma once

#include "attributecheck.h"
#include "topologycheck.h"
#include <QDateTime>
#include <QStringList>
#include <QJsonObject>
#include <array>

namespace osm::qa {

struct QualityMetric {
    QString name;
    qint64 checked = 0;
    qint64 failed = 0;
    double score() const;
};

struct QualityDimension {
    QString name;
    bool available = false;
    double score = 0;
    QVector<QualityMetric> metrics;
};

enum class QualityProfile { General, Roads, Buildings, Poi };

struct QualityOptions {
    QDateTime evaluatedAt = QDateTime::currentDateTimeUtc();
    double freshnessHalfLifeDays = 365.0;
    std::array<double, 4> weights{{.40, .25, .20, .15}};
    QualityProfile profile = QualityProfile::General;
    // Each group is required; keys within a group are alternatives (name|ref).
    QStringList requiredTagGroups;
    double recentDays = 365, staleDays = 1095;
    QString evidenceFile;
};
QualityOptions qualityPreset(QualityProfile profile);
QString qualityProfileName(QualityProfile profile);
QString validateQualityOptions(const QualityOptions &options);

struct QualityReport {
    // Order is stable: completeness, accuracy, consistency, timeliness.
    std::array<QualityDimension, 4> dimensions;
    QDateTime evaluatedAt;
    double freshnessHalfLifeDays = 365;
    std::array<double, 4> weights{};
    double total = 0;
    int availableDimensions = 0;
    qint64 elementCount = 0, timestampCount = 0, futureTimestampCount = 0;
    QualityProfile profile = QualityProfile::General;
    QStringList requiredTagGroups;
    double recentDays = 365, staleDays = 1095;
    // Recent, intermediate, old, future, unknown; covers all input elements.
    std::array<qint64, 5> ageBuckets{};
    qint64 profileElementCount = 0;
    QStringList evidenceNotes;
    QString evidenceFile;
    QJsonObject externalEvidence;
    QString error;
    bool ok() const { return error.isEmpty() && availableDimensions > 0; }
    bool provisional() const { return availableDimensions < 4 || timestampCount < elementCount
        || (profile != QualityProfile::General && (profileElementCount == 0 || requiredTagGroups.isEmpty())); }
    double availableWeightPercent() const;
};
bool comparableQualityReports(const QualityReport &a, const QualityReport &b);
bool comparableQualityTotals(const QualityReport &a, const QualityReport &b);

struct QualityComparison { QualityReport before, after; };

// Uses full counters, never the capped issue detail lists. Accuracy means rule
// conformance; without a reference survey it cannot measure geographic truth.
QualityReport scoreQuality(const OsmData &data, const TopologyReport &topology,
                           const AttributeReport &attributes,
                           const QualityOptions &options = {},
                           std::atomic_bool *cancel = nullptr,
                           std::function<void(double)> progress = {});

} // namespace osm::qa

Q_DECLARE_METATYPE(std::shared_ptr<osm::qa::QualityComparison>)
