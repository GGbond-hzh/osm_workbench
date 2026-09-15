#pragma once

#include <QIODevice>
#include <QString>

#include <atomic>
#include <functional>
#include <memory>

namespace osm {

class OsmData;

class OsmParser
{
public:
    virtual ~OsmParser() = default;

    virtual bool parse(QIODevice &in, OsmData &out, QString *error,
                       std::function<void(double)> progress = {},
                       std::atomic_bool *cancel = nullptr) = 0;

    static std::unique_ptr<OsmParser> createForPath(const QString &path);
};

} // namespace osm
