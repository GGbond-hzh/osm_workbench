#pragma once

#include "mapscene.h"
#include "algo/qa/topologycheck.h"
#include "algo/qa/attributecheck.h"
#include "issuecounts.h"
#include "algo/qa/qualityscore.h"

namespace app {
// One file owns its geometry/statistics/report. OSM IDs are local to this file;
// they are never merged into another file's node/way hash tables.
struct FileLayer {
    QString id;
    QString path;
    bool visible = true;
    int elements = 7;
    std::shared_ptr<osm::OsmData> data;
    std::shared_ptr<const MapScene> scene;
    double elapsedMs = 0;
    qint64 peakMemoryBytes = -1;
    QString error;
    std::shared_ptr<const osm::OsmData> editedData;
    bool modified = false; // working data differs from original source
    bool unsaved = false; // changes since the last successful export
    // 图层的符号系统（见 layerstyle.h）。空表示内置默认样式；不可变对象，
    // 渲染线程与界面线程共享同一份。
    LayerStylePtr style;
    std::shared_ptr<osm::qa::TopologyReport> topology;
    QString topologyText;
    std::shared_ptr<osm::qa::AttributeReport> attributes;
    double attributesElapsedMs = 0;
    double allChecksElapsedMs = 0;
    double topologyElapsedMs = 0;
    qint64 topologyPeakMemoryBytes = -1;
    IssueSnapshot issueBaseline;
    osm::qa::QualityReport quality, qualityBaseline;
    osm::qa::QualityOptions qualityOptions;
};
}
