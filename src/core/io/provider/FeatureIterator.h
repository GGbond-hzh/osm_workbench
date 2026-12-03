// ============================================================================
// core/io/provider/FeatureIterator.h —— 流式要素迭代器句柄
//
// 职责：值语义、move-only 的迭代器句柄；析构自动关闭底层后端。
// 用法：
//   FeatureIterator it = provider->getFeatures(request);
//   Feature f;
//   while (it.nextFeature(f)) { ... }
//   if (!it.lastError().isEmpty()) { ... }   // 取出错（正常结束为空）
// 生命周期：不拥有 Provider，不得比 Provider 活得久；Provider 的任何写操作
//       或事务操作都会使既有迭代器失效。
// 线程：与 Provider 同线程使用。
// ============================================================================

#pragma once

#include "osmcore_export.h"

#include "FeatureIteratorBackend.h"

#include <QtCore/qstring.h>

#include <memory>

namespace core {

class OSM_CORE_EXPORT FeatureIterator
{
public:
    FeatureIterator() noexcept = default;
    ~FeatureIterator();

    FeatureIterator(FeatureIterator &&other) noexcept;
    FeatureIterator &operator=(FeatureIterator &&other) noexcept;
    FeatureIterator(const FeatureIterator &) = delete;
    FeatureIterator &operator=(const FeatureIterator &) = delete;

    /** 取下一个要素；返回 false 时用 lastError() 区分正常结束与错误。 */
    bool nextFeature(Feature &feature);
    bool isValid() const;
    void close();
    QString lastError() const;

    /** 仅供 Provider 构造；外部调用方不应直接使用。 */
    explicit FeatureIterator(std::unique_ptr<FeatureIteratorBackend> backend);

private:
    std::unique_ptr<FeatureIteratorBackend> mBackend;
};

} // namespace core
