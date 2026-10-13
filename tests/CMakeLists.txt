# ============================================================================
# CMakeLists.txt（tests）—— 测试目标与 ctest 用例注册
#
# 作用：foreach 注册 4 个 Qt Test 单元测试（tst_model/tst_xmlparser/tst_io/
#       tst_stats，链接 osm_core + Qt6::Test）；注册 CLI 冒烟测试
#       cli_stats_smoke（用样例数据跑 osm_cli --stats 并正则匹配关键输出）；
#       单独编译 src/app/exportworker.cpp 组成 tst_exportworker，
#       并以 SAMPLE_OSM_PATH 宏注入样例文件路径。
# 思路：单元测试零外部文件依赖（QBuffer 内存数据）；仅冒烟测试与导出测试
#       需要真实文件。
# 调用：顶层启用 enable_testing() 后引入；运行 `ctest --test-dir build`。
# ============================================================================

foreach(test_name tst_model tst_xmlparser tst_io tst_stats)
    qt_add_executable(${test_name} ${test_name}.cpp)
    target_link_libraries(${test_name} PRIVATE osm_core Qt6::Test)
    add_test(NAME ${test_name} COMMAND ${test_name})
endforeach()

add_test(NAME cli_stats_smoke
         COMMAND osm_cli ${CMAKE_SOURCE_DIR}/data/sample/sample.osm --stats)
set_tests_properties(cli_stats_smoke PROPERTIES
    PASS_REGULAR_EXPRESSION "节点数: 4;路径数: 1;关系数: 1;highway: 3")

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

# Windows 下测试进程启动时需要 Qt 的 DLL，找不到就报 0xC0000135（STATUS_DLL_
# NOT_FOUND）。把本次配置实际找到的 Qt bin 目录注入每个测试进程的 PATH，
# 这样无论用哪种生成器/IDE，直接 `ctest --preset ...` 都能跑，不必先手动进
# MSVC 环境或调用 scripts\env.bat。
if(WIN32)
    get_property(_osm_all_tests DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}" PROPERTY TESTS)
    set_tests_properties(${_osm_all_tests} PROPERTIES
        ENVIRONMENT "PATH=$<TARGET_FILE_DIR:Qt6::Core>\;$ENV{PATH}")
endif()
