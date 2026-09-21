add_library(osm_core STATIC
    model/osmdata.cpp
    parser/osmparser.cpp
    parser/xmlparser.cpp
    parser/pbf/osmpbfparser.cpp
    io/osmbinaryreader.cpp
    io/osmbinarywriter.cpp
    io/osmjsonexporter.cpp
    stats/osmstats.cpp
)
target_include_directories(osm_core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(osm_core PUBLIC Qt6::Core)
# [改动] 新增：PBF 解析需要 zlib 解压，使用 Qt 自带 zlib（Qt6::ZlibPrivate，无需引入第三方库）
# 注：ZlibPrivate 组件已在顶层 CMakeLists.txt 的 find_package 中声明
target_link_libraries(osm_core PUBLIC Qt6::ZlibPrivate)
