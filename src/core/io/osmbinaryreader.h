#pragma once

#include <QString>

class QIODevice;

namespace osm {

class OsmData;

namespace io {

class OsmBinaryReader
{
public:
    bool read(QIODevice &in, OsmData &out, QString *error = nullptr);
};

} // namespace io
} // namespace osm
