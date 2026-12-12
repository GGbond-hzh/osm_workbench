#pragma once
#include "spatialexport.h"
#include <QVariant>
namespace osm::io {
class SpatialStore {
public:
    virtual ~SpatialStore() = default;
    virtual void row(const QString &table, const QVariantList &values) = 0;
    virtual void finish(const SpatialProgress &progress) = 0;
};
std::unique_ptr<SpatialStore> openSpatialStore(const SpatialTarget &target, std::atomic_bool *cancel);
}
