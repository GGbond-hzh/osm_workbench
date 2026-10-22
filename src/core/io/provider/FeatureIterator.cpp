// ============================================================================
// core/io/provider/FeatureIterator.cpp —— 迭代器句柄实现
// 说明见 FeatureIterator.h；这里只做后端转发与生命周期管理。
// ============================================================================

#include "io/provider/FeatureIterator.h"

namespace core {

FeatureIterator::FeatureIterator(std::unique_ptr<FeatureIteratorBackend> backend)
    : mBackend(std::move(backend))
{
}

FeatureIterator::~FeatureIterator()
{
    if (mBackend)
        mBackend->close();
}

FeatureIterator::FeatureIterator(FeatureIterator &&other) noexcept
    : mBackend(std::move(other.mBackend))
{
}

FeatureIterator &FeatureIterator::operator=(FeatureIterator &&other) noexcept
{
    if (this == &other)
        return *this;
    if (mBackend)
        mBackend->close();
    mBackend = std::move(other.mBackend);
    return *this;
}

bool FeatureIterator::nextFeature(Feature &feature)
{
    if (!mBackend)
        return false;
    return mBackend->next(feature);
}

bool FeatureIterator::isValid() const
{
    return mBackend && mBackend->isValid();
}

void FeatureIterator::close()
{
    if (mBackend)
        mBackend->close();
}

QString FeatureIterator::lastError() const
{
    return mBackend ? mBackend->lastError() : QString();
}

} // namespace core
