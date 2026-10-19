# ============================================================================
# CMakeLists.txt（tests）—— 测试目标与 ctest 用例注册
#
# 作用：foreach 注册 Qt Test 单元测试（tst_model/tst_xmlparser/tst_io/
#       tst_stats/tst_topology + 通用 core 模块的 tst_featureid/tst_fields，
#       链接 osm_core + Qt6::Test）；注册 CLI 冒烟测试（stats 与 topology）；
#       单独编译 src/app/exportworker.cpp 组成 tst_exportworker，
#       并以 SAMPLE_OSM_PATH 宏注入样例文件路径。
#       tst_geometry 依赖 GEOS，装好后自动加入（见文件末尾）。
# 思路：单元测试零外部文件依赖（QBuffer 内存数据）；仅冒烟测试与导出测试
#       需要真实文件。
# 调用：顶层启用 enable_testing() 后引入；运行 `ctest --test-dir build`。
# ============================================================================

foreach(test_name tst_model tst_xmlparser tst_io tst_stats tst_topology tst_featureid tst_fields tst_feature tst_crs tst_datasourceuri tst_memoryprovider tst_providerregistry tst_postgresprovider)
    qt_add_executable(${test_name} ${test_name}.cpp)
    target_link_libraries(${test_name} PRIVATE osm_core Qt6::Test)
    add_test(NAME ${test_name} COMMAND ${test_name})
endforeach()

add_test(NAME cli_stats_smoke
         COMMAND osm_cli ${CMAKE_SOURCE_DIR}/data/sample/sample.osm --stats)
set_tests_properties(cli_stats_smoke PROPERTIES
    PASS_REGULAR_EXPRESSION "节点数: 4;路径数: 1;关系数: 1;highway: 3")

# 拓扑检查冒烟：样例数据里的三类问题是照着几何关系摆好的，数字是手工数出来的
# 硬指标（2 处悬挂边中 1 处确认、1 个孤立节点、1 组重复节点涉及 2 个节点），
# 任何一条对不上都说明算法口径被改动了
add_test(NAME cli_topology_smoke
         COMMAND osm_cli ${CMAKE_SOURCE_DIR}/data/sample/topology_sample.osm --topology)
# 正则里刻意不用圆括号：CTest 的正则转义规则与 CMake 字符串转义叠在一起容易踩坑
set_tests_properties(cli_topology_smoke PROPERTIES
    PASS_REGULAR_EXPRESSION
        "悬挂边 2、孤立节点 1、重复节点组 1;其中确认断链 1、待确认 1;涉及 2 个节点;扫描要素: 节点 15、路径 4、关系 1")

# tst_exportworker 直接编译 app 侧的 ExportWorker 实现
qt_add_executable(tst_exportworker
    tst_exportworker.cpp
    ${CMAKE_SOURCE_DIR}/src/app/exportworker.cpp
)
target_include_directories(tst_exportworker PRIVATE ${CMAKE_SOURCE_DIR}/src/app)
target_link_libraries(tst_exportworker PRIVATE osm_core Qt6::Test)
target_compile_definitions(tst_exportworker PRIVATE
    SAMPLE_OSM_PATH="${CMAKE_SOURCE_DIR}/data/sample/sample.osm")
add_test(NAME tst_exportworker COMMAND tst_exportworker)

# tst_geometry 依赖 GEOS，与 src/core 的 OSM_WB_WITH_GEOS 保持一致开关；
# 装好 GEOS 后重新配置自动加入。
if(OSM_WB_WITH_GEOS)
    qt_add_executable(tst_geometry tst_geometry.cpp)
    target_link_libraries(tst_geometry PRIVATE osm_core Qt6::Test)
    add_test(NAME tst_geometry COMMAND tst_geometry)
endif()

# tst_sqliteprovider 需要 sqlite3 开发文件；测试自己建 SpatiaLite 库。
# 运行期找不到 mod_spatialite 时用例内部 QSKIP。
if(OSM_WB_WITH_SQLITE)
    qt_add_executable(tst_sqliteprovider tst_sqliteprovider.cpp)
    target_link_libraries(tst_sqliteprovider PRIVATE osm_core Qt6::Test SQLite3::SQLite3)
    add_test(NAME tst_sqliteprovider COMMAND tst_sqliteprovider)
endif()

# Windows 下测试进程启动时需要 Qt 的 DLL，找不到就报 0xC0000135（STATUS_DLL_
# NOT_FOUND）。把本次配置实际找到的 Qt bin 目录注入每个测试进程的 PATH，
# 这样无论用哪种生成器/IDE，直接 `ctest --preset ...` 都能跑，不必先手动进
# MSVC 环境或调用 scripts\env.bat。
if(WIN32)
    get_property(_osm_all_tests DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}" PROPERTY TESTS)

    # 顺序即 DLL 解析优先级：Qt → GEOS → SQLite → SpatiaLite → PostgreSQL。
    # GEOS 放在 SpatiaLite 目录之前，让 mod_spatialite 复用项目已加载的
    # geos_c.dll；sqlite3.dll 优先取 OSM_SQLITE_ROOT\bin（与头文件同源）。
    set(_osm_path "$<TARGET_FILE_DIR:Qt6::Core>")
    if(OSM_WB_WITH_GEOS)
        string(APPEND _osm_path ";$<TARGET_FILE_DIR:GEOS::geos_c>")
    endif()
    if(OSM_WB_WITH_SQLITE AND DEFINED ENV{OSM_SQLITE_ROOT})
        file(TO_CMAKE_PATH "$ENV{OSM_SQLITE_ROOT}" _osm_sqlite_root)
        string(APPEND _osm_path ";${_osm_sqlite_root}/bin")
    endif()
    if(DEFINED ENV{OSM_SPATIALITE_ROOT})
        file(TO_CMAKE_PATH "$ENV{OSM_SPATIALITE_ROOT}" _osm_spatialite_root)
        string(APPEND _osm_path ";${_osm_spatialite_root}")
    endif()
    if(DEFINED ENV{OSM_PG_ROOT})
        file(TO_CMAKE_PATH "$ENV{OSM_PG_ROOT}" _osm_pg_root)
        string(APPEND _osm_path ";${_osm_pg_root}/bin")
    endif()
    string(APPEND _osm_path ";$ENV{PATH}")

    # ENVIRONMENT 属性是列表；把 PATH 内部的 ';' 转义，避免被拆成多个条目。
    string(REPLACE ";" "\\;" _osm_path_escaped "${_osm_path}")
    set_tests_properties(${_osm_all_tests} PROPERTIES
        ENVIRONMENT "PATH=${_osm_path_escaped}")
endif()
