// ============================================================================
// core/osmcore_export.h —— osm_core 动态库的符号导出宏
//
// 作用：osm_core 从静态库改为 SHARED 后，Windows 上跨 DLL 引用类的成员函数
//       与静态数据（vtable、staticMetaObject）都必须显式标注 dllexport/dllimport，
//       否则链接期报"无法解析的外部符号"，或运行期访问到另一份副本。
// 用法：只在"需要跨边界"的类声明前写 OSM_CORE_EXPORT，例如
//           class OSM_CORE_EXPORT DataProvider : public QObject { ... };
//       编译库本身时由 CMake 定义 OSM_CORE_LIBRARY，于是宏展开为 dllexport；
//       使用方（app / cli / tests / 插件）看到的是 dllimport。
// 注意：不要指望 WINDOWS_EXPORT_ALL_SYMBOLS 覆盖类。它只导出符号表里的
//       函数，QObject 子类的 staticMetaObject 与 vtable 属于数据符号，
//       漏标的表现是一堆以 qt_meta_ 开头的未解析符号，很难一眼看懂。
// ============================================================================

#pragma once

#if defined(_WIN32) || defined(__CYGWIN__)
#  if defined(OSM_CORE_LIBRARY)
#    define OSM_CORE_EXPORT __declspec(dllexport)
#  else
#    define OSM_CORE_EXPORT __declspec(dllimport)
#  endif
#elif defined(__GNUC__) || defined(__clang__)
#  define OSM_CORE_EXPORT __attribute__((visibility("default")))
#else
#  define OSM_CORE_EXPORT
#endif
