// ============================================================================
// core/io/provider/DataProvider.cpp —— 抽象基类实现
// 说明见 DataProvider.h；这里只有默认事务行为与 ensureOpen。
// ============================================================================

#include "io/provider/DataProvider.h"

namespace core {

DataProvider::DataProvider(QObject *parent)
    : QObject(parent)
{
}

DataProvider::~DataProvider() = default;

bool DataProvider::beginTransaction()
{
    setLastError(QStringLiteral("数据源不支持事务"));
    return false;
}

bool DataProvider::commitTransaction()
{
    setLastError(QStringLiteral("数据源不支持事务"));
    return false;
}

bool DataProvider::rollbackTransaction()
{
    setLastError(QStringLiteral("数据源不支持事务"));
    return false;
}

bool DataProvider::inTransaction() const
{
    return false;
}

bool DataProvider::ensureOpen()
{
    if (!isValid()) {
        setLastError(QStringLiteral("数据源未打开或已关闭"));
        return false;
    }
    return true;
}

} // namespace core
