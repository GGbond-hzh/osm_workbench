#pragma once
#include "data/osm/osmdata.h"
#include <array>
#include <QMetaType>
#include <memory>
#include <atomic>
#include <functional>

namespace osm::qa {
enum class AttributeType { RoadName, RoadClass, Oneway };
enum class AttributeSeverity { Error, Warning, Info };
struct AttributeIssue {
    qint64 wayId = 0;
    AttributeSeverity severity = AttributeSeverity::Warning;
    QString code, current, suggestion, reason;
    double confidence = -1; // Heuristic reference score, not a probability.
    qint64 firstNode = 0, lastNode = 0, relatedNode = 0;
    bool startValid = false, endValid = false, locationValid = false;
    double startLon = 0, startLat = 0, endLon = 0, endLat = 0;
    double lon = 0, lat = 0;
};
struct AttributeOptions { qsizetype maxDetailsPerType = 10000; };
struct AttributeReport {
    std::array<QVector<AttributeIssue>, 3> details;
    std::array<qint64, 3> counts{};
    std::array<bool, 3> truncated{};
    qint64 scannedWays = 0, roadWays = 0, nameChecked = 0, onewayChecked = 0;
    QString error;
    bool ok() const { return error.isEmpty(); }
};
AttributeReport checkAttributes(const OsmData &data, const AttributeOptions &options = {},
                                std::function<void(double)> progress = {},
                                std::atomic_bool *cancel = nullptr);
QString attributeTypeName(AttributeType type);
QString attributeSeverityName(AttributeSeverity severity);
}

Q_DECLARE_METATYPE(std::shared_ptr<osm::qa::AttributeReport>)
