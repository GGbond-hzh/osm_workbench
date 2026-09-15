#pragma once

#include "model/element.h"

#include <QHash>

namespace osm {

struct Bounds {
    bool valid = false;
    double minLat = 0.0;
    double minLon = 0.0;
    double maxLat = 0.0;
    double maxLon = 0.0;
};

class OsmData
{
public:
    void clear();
    bool isEmpty() const;

    QHash<qint64, Node> nodes;
    QHash<qint64, Way> ways;
    QHash<qint64, Relation> relations;
    Bounds bounds;
    QString sourceFile;
};

} // namespace osm
