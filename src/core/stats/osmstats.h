#pragma once

#include <QString>
#include <QVector>

namespace osm {

class OsmData;

struct TagCount {
    QString key;
    qint64 count = 0;
};

struct OsmStats {
    qint64 nodeCount = 0;
    qint64 wayCount = 0;
    qint64 relationCount = 0;
    // 按 count 降序；count 相同按 key 升序
    QVector<TagCount> tagKeyCounts;
};

OsmStats computeStats(const OsmData &data);

} // namespace osm
