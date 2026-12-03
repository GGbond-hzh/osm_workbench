// ============================================================================
// core/io/provider/FeatureIteratorBackend.h —— 迭代器后端接口
//
// 职责：FeatureIterator 的内部实现接口，由各 Provider 实现。对外代码不应
//       直接使用；Provider 通过 FeatureIterator(std::unique_ptr<Backend>)
//       构造返回给调用方的值语义句柄。
// 约定：next() 返回 false 时，lastError() 为空表示正常结束、非空表示出错。
//       迭代器不拥有 Provider，且不得比 Provider 活得久。
// ============================================================================

#pragma once

#include "osmcore_export.h"

#include "data/feature/Feature.h"

#include <QtCore/qstring.h>

namespace core {

class OSM_CORE_EXPORT FeatureIteratorBackend
{
public:
    virtual ~FeatureIteratorBackend() = default;

    virtual bool next(Feature &feature) = 0;
    virtual void close() = 0;
    virtual bool isValid() const = 0;
    virtual QString lastError() const = 0;
};

} // namespace core
