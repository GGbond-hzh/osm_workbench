# ============================================================================
# CMakeLists.txt（src/cli）—— 命令行可执行目标 osm_cli
#
# 作用：编译命令行程序（单文件 main.cpp），链接 osm_core；Windows 下额外
#       链接 psapi（PeakWorkingSetSize 峰值内存统计）。
# 思路：薄前端，全部逻辑复用 osm_core，保证与 GUI 行为一致。
# 调用：顶层 CMakeLists 以 add_subdirectory 引入。
# ============================================================================

qt_add_executable(osm_cli main.cpp)
target_link_libraries(osm_cli PRIVATE osm_core Qt6::Core)
if(WIN32)
    target_link_libraries(osm_cli PRIVATE psapi)
endif()

# 构建期把 Qt / GEOS / SQLite / SpatiaLite 运行库拷到 exe 同目录（见顶层 CMakeLists）
if(WIN32)
    osm_deploy_runtime_dlls(osm_cli)
endif()
