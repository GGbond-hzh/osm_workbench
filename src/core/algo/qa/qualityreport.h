#pragma once
#include "qualityscore.h"
#include <QJsonObject>

namespace osm::qa {
// Both GUI and CLI export the same versioned report. Missing values are JSON null.
QJsonObject qualityReportJson(const QualityReport &report, const QString &source,
                              const QualityReport &baseline = {});
QString qualityReportHtml(const QualityReport &report, const QString &source,
                          const QualityReport &baseline = {});
// Atomic UTF-8 write; refuses invalid scores and overwriting the source dataset.
bool saveQualityReport(const QString &path, const QualityReport &report,
                       const QString &source, const QualityReport &baseline = {},
                       QString *error = nullptr);
} // namespace osm::qa
