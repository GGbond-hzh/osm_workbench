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

# 共享库：插件要链接 osm_core，静态库会让每个模块各持一份静态数据
# （最要命的是 DataProviderRegistry 的单例），因此这里必须是 SHARED。
add_library(osm_core SHARED
    data/osm/osmdata.cpp
    algo/diff/osmdiff.cpp
    io/parser/osmparser.cpp
    io/parser/xmlparser.cpp
    io/parser/pbf/osmpbfparser.cpp
    io/datacache.cpp
    io/format/osmbinaryreader.cpp
    io/format/osmbinarywriter.cpp
    io/format/osmjsonexporter.cpp
    io/format/osmxmlwriter.cpp
    io/format/osmxmlwriter.h
    io/format/projectfile.cpp
    io/format/navdata.cpp
    io/format/navwire.cpp
    io/format/navreader.cpp
    io/format/navwriter.cpp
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

    # 插件 ABI：BuildKey 有 .cpp 实现（跨模块符号），接口头文件是 header-only
    plugin/buildkey.cpp
)
target_include_directories(osm_core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})

# 编译库本身时定义 OSM_CORE_LIBRARY，让 osmcore_export.h 展开为 dllexport；
# 使用方（app / cli / tests / 插件）看到的是 dllimport。
target_compile_definitions(osm_core PRIVATE OSM_CORE_LIBRARY)

# 工程版本号（major*10000 + minor*100 + patch）压成整数，供插件 ABI 校验。
# PUBLIC：插件也要拿到同一个值，否则 BuildKey 比对必然失败。
target_compile_definitions(osm_core PUBLIC OSM_WB_VERSION_NUMBER=${OSM_WB_VERSION_NUMBER})

# 函数符号交给 .def 自动导出，避免给上百个自由函数逐个加宏；
# 类的静态数据（QObject 的 staticMetaObject、vtable）.def 覆盖不到，
# 由 osmcore_export.h 的 OSM_CORE_EXPORT 显式标注（provider 族已加）。
set_target_properties(osm_core PROPERTIES WINDOWS_EXPORT_ALL_SYMBOLS ON)

target_link_libraries(osm_core PUBLIC Qt6::Core Qt6::Sql)
find_package(PostgreSQL QUIET)
if(PostgreSQL_FOUND)
    # PostgreSQL on Windows also ships zlib.h. Keep it out of the Qt PBF reader.
    target_link_libraries(osm_core PRIVATE ${PostgreSQL_LIBRARIES})
    set_property(SOURCE io/format/spatialstore.cpp APPEND PROPERTY INCLUDE_DIRECTORIES "${PostgreSQL_INCLUDE_DIRS}")
    target_compile_definitions(osm_core PRIVATE OSM_WB_HAVE_PQ_EXPORT)

    # libpq 是 osm_core.dll 导入表里的硬依赖：缺了它整个程序起不来，而且症状
    # 很有迷惑性——双击 exe 直接没反应（加载器报"找不到 libpq.dll"），
    # scripts\run.bat 却正常，因为它把 %OSM_PG_ROOT%\bin 塞进了 PATH。
    # 这里把 libpq 和它自己的依赖（gssapi64）一起部署到 exe 同目录。
    # 用 PARENT_SCOPE 追加：OSM_RUNTIME_DLLS 由顶层维护，src/core 先于
    # src/app 被处理，因此 app/cli 调用 osm_deploy_runtime_dlls() 时列表已完整。
    if(WIN32 AND PostgreSQL_LIBRARY)
        get_filename_component(_pq_lib_dir "${PostgreSQL_LIBRARY}" DIRECTORY)
        get_filename_component(_pq_prefix "${_pq_lib_dir}" DIRECTORY)
        # gssapi64 是 libpq 的导入依赖，它自己又带一串 MIT Kerberos 的库；
        # 少一个就整条链加载失败（症状同样是"双击没反应"）。
        foreach(_pq_dll libpq.dll gssapi64.dll krb5_64.dll k5sprt64.dll comerr64.dll)
            foreach(_candidate "${_pq_prefix}/bin/${_pq_dll}" "${_pq_lib_dir}/${_pq_dll}")
                if(EXISTS "${_candidate}")
                    list(APPEND OSM_RUNTIME_DLLS "${_candidate}")
                    break()
                endif()
            endforeach()
        endforeach()
        set(OSM_RUNTIME_DLLS "${OSM_RUNTIME_DLLS}" PARENT_SCOPE)
    endif()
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
