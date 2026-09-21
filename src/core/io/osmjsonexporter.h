#pragma once

#include <QString>

class QIODevice;

namespace osm {

class OsmData;

namespace io {

class OsmJsonExporter
{
public:
    bool write(QIODevice &out, const OsmData &data, QString *error = nullptr);
};

} // namespace io
} // namespace osm
