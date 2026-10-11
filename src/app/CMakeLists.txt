# ============================================================================
# CMakeLists.txt（src/app）—— GUI 可执行目标 osm_workbench
#
# 作用：编译 GUI 程序（main/appcontroller/parseworker/exportworker/
#       tagcountmodel + qml/ 资源），链接 osm_core 与 Qml/Quick；
#       Windows 下链接 psapi（峰值内存查询）；注册 QML 模块 OSMWorkbench
#       与中文翻译；由顶层配置 windeployqt 部署。
# 思路：QML 文件经 qt_add_qml_module 编进资源（URI = OSMWorkbench），
#       运行时不依赖外部 .qml 文件。
# 调用：顶层 CMakeLists 以 add_subdirectory 引入。
# ============================================================================

qt_add_executable(osm_workbench WIN32 MACOSX_BUNDLE
    main.cpp
    appcontroller.cpp
    appcontroller.h
    exportworker.cpp
    exportworker.h
    tagcountmodel.cpp
    tagcountmodel.h
    parseworker.cpp
    parseworker.h
)
target_link_libraries(osm_workbench PRIVATE osm_core Qt6::Qml Qt6::Quick)

# QML 模块：QML 文件随资源编译进可执行文件，模块 URI 为 OSMWorkbench
qt_add_qml_module(osm_workbench
    URI OSMWorkbench
    VERSION 1.0
    QML_FILES
        qml/Main.qml
        qml/OverviewPage.qml
        qml/TagsPage.qml
)

# [改动] 新增：Windows 下链接 psapi 系统库，用于测量进程内存占用（GetProcessMemoryInfo）
if(WIN32)
    target_link_libraries(osm_workbench PRIVATE psapi)
endif()

qt_add_translations(osm_workbench TS_FILES ${CMAKE_SOURCE_DIR}/resources/osm_workbench_zh_CN.ts)
