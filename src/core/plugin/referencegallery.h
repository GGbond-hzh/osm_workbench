#pragma once
#include <QJsonObject>

namespace core::plugin {
// Optional, versioned capability. No generic command dispatch or plugin loading.
struct ReferenceGalleryV1 {
    virtual ~ReferenceGalleryV1() = default;
    virtual bool galleryReady() const = 0;
    virtual QString galleryCall(const QString &id, const QJsonObject &args, QJsonObject &out) = 0;
};
}
