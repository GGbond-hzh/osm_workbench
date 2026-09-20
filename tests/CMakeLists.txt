foreach(test_name tst_model tst_xmlparser tst_io tst_stats tst_cleaner)
    qt_add_executable(${test_name} ${test_name}.cpp)
    target_link_libraries(${test_name} PRIVATE osm_core Qt6::Test)
    add_test(NAME ${test_name} COMMAND ${test_name})
endforeach()

add_test(NAME cli_stats_smoke
         COMMAND osm_cli ${CMAKE_SOURCE_DIR}/data/sample/sample.osm --stats)
set_tests_properties(cli_stats_smoke PROPERTIES
    PASS_REGULAR_EXPRESSION "节点数: 4;路径数: 1;关系数: 1;highway: 3")
