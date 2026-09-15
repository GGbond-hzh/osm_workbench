qt_add_executable(osm_workbench WIN32 MACOSX_BUNDLE
    main.cpp
    mainwindow.cpp
    mainwindow.h
    mainwindow.ui
    parseworker.cpp
    parseworker.h
)
target_link_libraries(osm_workbench PRIVATE osm_core Qt6::Widgets)
qt_add_translations(osm_workbench TS_FILES ${CMAKE_SOURCE_DIR}/resources/osm_workbench_zh_CN.ts)
