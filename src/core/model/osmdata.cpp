#include "model/osmdata.h"

namespace osm {

void OsmData::clear()
{
    nodes.clear();
    ways.clear();
    relations.clear();
    bounds = Bounds{};
    sourceFile.clear();
}

bool OsmData::isEmpty() const
{
    return nodes.isEmpty() && ways.isEmpty() && relations.isEmpty();
}

} // namespace osm
