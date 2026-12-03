# ============================================================================
# CMakeLists.txt（src/core）—— 核心静态库 osm_core
#
# 作用：把 data/io/algo 三个分层的源码编译为静态库 osm_core，
#       链接 Qt6::Core 与 Qt6::ZlibPrivate（PBF 解压）。
# 思路：核心库不依赖 GUI（Qml/Quick），保证可被 CLI、测试与后续批处理工具
#       复用；以 src/core 为头文件根目录（#include "data/osm/..." 风格）。
# 分层见 docs/design/core-library-design.md：data 数据层 / io 进出层 /
# algo 算法层 / layer 图层层（VectorLayer 落地后加入）。
# 调用：被 src/app、src/cli、tests 以 target_link_libraries 链接。
# ============================================================================

add_library(osm_core STATIC
    data/osm/osmdata.cpp
    io/parser/osmparser.cpp
    io/parser/xmlparser.cpp
    io/parser/pbf/osmpbfparser.cpp
    io/datacache.cpp
    io/format/osmbinaryreader.cpp
    io/format/osmbinarywriter.cpp
    io/format/osmjsonexporter.cpp
    io/format/projectfile.cpp
    io/format/navdata.cpp
    io/format/navwire.cpp
    io/format/navreader.cpp
    io/format/navwriter.cpp
    io/format/navdatabase.cpp
    io/format/spatialexport.cpp
    io/format/spatialstore.cpp
    algo/stats/osmstats.cpp
    algo/qa/topologycheck.cpp
    algo/qa/attributecheck.cpp
    algo/qa/qualityscore.cpp
    algo/qa/qualityreport.cpp
    algo/qa/qualityevidence.cpp
    algo/cleaner/topologyclean.cpp
    algo/cleaner/attributeclean.cpp
    data/feature/Fields.cpp
    data/feature/Feature.cpp
    data/geometry/CoordinateReferenceSystem.cpp
    data/geometry/CoordinateTransform.cpp
    data/geometry/CrsCatalog.cpp
    io/provider/DataProvider.cpp
    io/provider/DataSourceURI.cpp
    io/provider/FeatureIterator.cpp
    io/provider/SqlSession.cpp
    io/provider/MemoryDataProvider.cpp
    io/provider/PostgresDataProvider.cpp
    io/provider/DataProviderRegistry.cpp
)
target_include_directories(osm_core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(osm_core PUBLIC Qt6::Core Qt6::Sql)
find_package(PostgreSQL QUIET)
if(PostgreSQL_FOUND)
    # PostgreSQL on Windows also ships zlib.h. Keep it out of the Qt PBF reader.
    target_link_libraries(osm_core PRIVATE ${PostgreSQL_LIBRARIES})
    set_property(SOURCE io/format/spatialstore.cpp APPEND PROPERTY INCLUDE_DIRECTORIES "${PostgreSQL_INCLUDE_DIRS}")
    target_compile_definitions(osm_core PRIVATE OSM_WB_HAVE_PQ_EXPORT)
endif()
# [改动] 新增：PBF 解析需要 zlib 解压，使用 Qt 自带 zlib（Qt6::ZlibPrivate，无需引入第三方库）
# 注：ZlibPrivate 组件已在顶层 CMakeLists.txt 的 find_package 中声明
target_link_libraries(osm_core PUBLIC Qt6::ZlibPrivate)

# ---- SQLite / SpatiaLite Provider（可选；探测结果在顶层 CMakeLists.txt）----
if(OSM_WB_WITH_SQLITE)
    target_sources(osm_core PRIVATE io/provider/SqliteDataProvider.cpp)
    target_link_libraries(osm_core PUBLIC SQLite3::SQLite3)
    # PUBLIC 让 tests 据此加入 tst_sqliteprovider、注册表据此注册 sqlite
    target_compile_definitions(osm_core PUBLIC OSM_WB_HAVE_SQLITE)
endif()

# ---- 通用 GIS 几何模块（GEOS 可选依赖；查找与 OSM_WB_WITH_GEOS 在顶层
#      CMakeLists.txt，因为导入目标 GEOS::geos_c 的作用域按目录划分）-------
if(OSM_WB_WITH_GEOS)
    target_sources(osm_core PRIVATE data/geometry/Geometry.cpp)
    target_link_libraries(osm_core PUBLIC GEOS::geos_c)
    # PUBLIC 让 tests 同步感知：tst_feature/tst_geometry 里的几何用例据此开关
    target_compile_definitions(osm_core PUBLIC OSM_WB_HAVE_GEOS)
else()
    # 桩实现保证 Geometry 的符号齐全，Feature 等按值持有 Geometry 的类仍可链接
    target_sources(osm_core PRIVATE data/geometry/GeometryStub.cpp)
endif()
