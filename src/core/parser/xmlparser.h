#pragma once

#include "parser/osmparser.h"

namespace osm {

class XmlOsmParser : public OsmParser
{
public:
    bool parse(QIODevice &in, OsmData &out, QString *error,
               std::function<void(double)> progress = {},
               std::atomic_bool *cancel = nullptr) override;
};

} // namespace osm
