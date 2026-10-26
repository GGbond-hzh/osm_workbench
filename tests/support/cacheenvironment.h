#pragma once

#include <QtGlobal>

#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace test_support {

// src/core/io/datacache.cpp 在 Windows 可用物理内存低于总内存的 1/8 时
// 会主动放弃解析缓存，避免在内存紧张时继续保留数据快照。缓存不是功能
// 保证，依赖缓存的测试在这种环境下应跳过复用断言，而不是判为回归。
inline bool parsedDataCacheExpected()
{
#ifdef Q_OS_WIN
    MEMORYSTATUSEX state{};
    state.dwLength = sizeof(state);
    if (GlobalMemoryStatusEx(&state))
        return state.ullAvailPhys >= state.ullTotalPhys / 8;
#endif
    return true;
}

} // namespace test_support
