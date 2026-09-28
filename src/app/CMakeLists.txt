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
