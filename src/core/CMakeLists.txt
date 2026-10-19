# ============================================================================
# CMakeLists.txt（src/core）—— 核心静态库 osm_core
#
# 作用：把 model/parser/io/stats/qa 的源码编译为静态库 osm_core，
#       链接 Qt6::Core 与 Qt6::ZlibPrivate（PBF 解压）。
# 思路：核心库不依赖 GUI（Qml/Quick），保证可被 CLI、测试与后续批处理工具
#       复用；以 src/core 为头文件根目录（#include "model/..." 风格）。
# 调用：被 src/app、src/cli、tests 以 target_link_libraries 链接。
# ============================================================================

add_library(osm_core STATIC
    model/osmdata.cpp
    parser/osmparser.cpp
    parser/xmlparser.cpp
    parser/pbf/osmpbfparser.cpp
    io/datacache.cpp
    io/osmbinaryreader.cpp
    io/osmbinarywriter.cpp
    io/osmjsonexporter.cpp
    stats/osmstats.cpp
    qa/topologycheck.cpp
    qa/attributecheck.cpp
)
target_include_directories(osm_core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(osm_core PUBLIC Qt6::Core)
# [改动] 新增：PBF 解析需要 zlib 解压，使用 Qt 自带 zlib（Qt6::ZlibPrivate，无需引入第三方库）
# 注：ZlibPrivate 组件已在顶层 CMakeLists.txt 的 find_package 中声明
target_link_libraries(osm_core PUBLIC Qt6::ZlibPrivate)
