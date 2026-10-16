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
    io/osmbinaryreader.cpp
    io/osmbinarywriter.cpp
    io/osmjsonexporter.cpp
    stats/osmstats.cpp
    qa/topologycheck.cpp
    feature/Fields.cpp
    feature/Feature.cpp
    geometry/CoordinateReferenceSystem.cpp
)
target_include_directories(osm_core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(osm_core PUBLIC Qt6::Core)
# [改动] 新增：PBF 解析需要 zlib 解压，使用 Qt 自带 zlib（Qt6::ZlibPrivate，无需引入第三方库）
# 注：ZlibPrivate 组件已在顶层 CMakeLists.txt 的 find_package 中声明
target_link_libraries(osm_core PUBLIC Qt6::ZlibPrivate)

# ---- 通用 GIS 几何模块（GEOS 可选依赖；查找与 OSM_WB_WITH_GEOS 在顶层
#      CMakeLists.txt，因为导入目标 GEOS::geos_c 的作用域按目录划分）-------
if(OSM_WB_WITH_GEOS)
    target_sources(osm_core PRIVATE geometry/Geometry.cpp)
    target_link_libraries(osm_core PUBLIC GEOS::geos_c)
    # PUBLIC 让 tests 同步感知：tst_feature/tst_geometry 里的几何用例据此开关
    target_compile_definitions(osm_core PUBLIC OSM_WB_HAVE_GEOS)
else()
    # 桩实现保证 Geometry 的符号齐全，Feature 等按值持有 Geometry 的类仍可链接
    target_sources(osm_core PRIVATE geometry/GeometryStub.cpp)
endif()
