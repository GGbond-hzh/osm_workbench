# ============================================================================
# CMakeLists.txt（src/app）—— GUI 可执行目标 osm_workbench
#
# 作用：编译 GUI 程序（main/appcontroller/parseworker/exportworker/
#       tagcountmodel + ui/ 下的全部 QtWidgets 界面代码），链接 osm_core 与
#       Qt6::Widgets；Windows 下链接 psapi（峰值内存查询）；打包中文翻译；
#       由顶层配置 windeployqt 部署。
# 思路：界面层已从 QML 重写为 QtWidgets，代码集中在 ui/ 子目录，并按
#       「外壳 / 面板 / 控件」三层分目录。这里额外把 src/app 加进包含路径，
#       于是 ui/ 内部可以用 "appcontroller.h"、"ui/theme.h" 这样的短路径互相
#       引用，不必写 "../../" 相对路径。
#       exportworker.cpp 必须留在本目录（tests/CMakeLists.txt 直接编译它）。
# 调用：顶层 CMakeLists 以 add_subdirectory 引入。
# ============================================================================

qt_add_executable(osm_workbench WIN32 MACOSX_BUNDLE
    main.cpp
    mapscene.cpp
    mapindex.cpp
    maprenderer.cpp
    mapoverview.cpp
    mapscene.h

    # ---- 标注引擎（候选抽取 + 屏幕空间放置） ----
    labelmodel.cpp
    labelmodel.h
    labelplacer.cpp
    labelplacer.h

    # ---- 非界面部分 ----
    editing.cpp
    editmodel.cpp
    editmodel.h
    layerstyle.cpp
    layerstyle.h
    appcontroller.cpp
    databasetable.cpp
    databasetable.h
    vectorlayers.cpp
    vectorlayers.h
    filelayers.cpp
    filelayer.h
    fileassociation.cpp
    fileassociation.h
    appcontroller.h
    exportworker.cpp
    exportworker.h
    reprojectworker.cpp
    reprojectworker.h
    layerexportworker.cpp
    layerexportworker.h
    tagcountmodel.cpp
    tagcountmodel.h
    parseworker.cpp
    parseworker.h
    allchecksworker.cpp
    allchecksworker.h
    attributeworker.cpp
    attributeworker.h
    topologyworker.cpp
    topologyworker.h
    cleanworker.cpp
    cleanworker.h
    batchprocessworker.cpp
    batchprocessworker.h

    # ---- Browser ----
    browser/browserdrag.cpp
    browser/browserdrag.h
    browser/browserfiletypes.cpp
    browser/browserfiletypes.h
    browser/browsersettings.cpp
    browser/browsersettings.h
    browser/browserworker.cpp
    browser/browserworker.h

    # ---- 插件宿主与加载器 ----
    plugin/apppluginhost.cpp
    plugin/apppluginhost.h
    plugin/pluginmanager.cpp
    plugin/pluginmanager.h

    # ---- 界面外壳 ----
    ui/mainwindow.cpp
    ui/mainwindow.h
    ui/theme.cpp
    ui/glassstyle.cpp
    ui/glassstyle.h
    ui/widgets/componenttoolbar.cpp
    ui/widgets/componenttoolbar.h
    ui/widgets/toolboxlauncher.cpp
    ui/widgets/toolboxlauncher.h
    ui/theme.h
    ui/thememanager.cpp
    ui/thememanager.h
    ui/icons.cpp
    ui/icons.h
    ui/featurecatalog.cpp
    ui/featurecatalog.h
    ui/plannedfeaturedialog.cpp
    ui/plannedfeaturedialog.h
    ui/formatutils.h
    ui/dialogs/databaseconnectdialog.cpp
    ui/dialogs/databaseconnectdialog.h
    ui/dialogs/pluginmanagerdialog.cpp
    ui/dialogs/pluginmanagerdialog.h
    ui/dialogs/postgresconnectiondialog.cpp
    ui/dialogs/postgresconnectiondialog.h
    ui/dialogs/sqlconsoledialog.cpp
    ui/dialogs/sqlconsoledialog.h
    ui/dialogs/newtabledialog.cpp
    ui/dialogs/newtabledialog.h
    ui/dialogs/layerpropertiesdialog.cpp
    ui/dialogs/layerpropertiesdialog.h
    ui/dialogs/reprojectdialog.cpp
    ui/dialogs/reprojectdialog.h
    ui/dialogs/batchprocessdialog.cpp
    ui/dialogs/batchprocessdialog.h

    # ---- 自绘控件 ----
    ui/widgets/mapcanvaswidget.cpp
    ui/widgets/mapcanvaswidget.h
    ui/widgets/statcardwidget.cpp
    ui/widgets/statcardwidget.h
    ui/widgets/qualitycharts.cpp
    ui/widgets/qualitycharts.h
    ui/widgets/taskprogresswidget.cpp
    ui/widgets/taskprogresswidget.h
    ui/widgets/collapsiblesection.h
    ui/widgets/tagbardelegate.cpp
    ui/widgets/tagbardelegate.h

    # ---- 停靠面板 ----
    ui/docks/overviewdock.cpp
    ui/docks/overviewdock.h
    ui/docks/toolboxdock.cpp
    ui/docks/toolboxdock.h
    ui/docks/tagdistributiondock.cpp
    ui/docks/tagdistributiondock.h
    ui/docks/propertiesdock.cpp
    ui/docks/propertiesdock.h
    ui/docks/allchecksdock.cpp
    ui/docks/allchecksdock.h
    ui/docks/attributedock.cpp
    ui/docks/attributedock.h
    ui/docks/editordock.cpp
    ui/docks/editordock.h
    ui/docks/featureinfodock.cpp
    ui/docks/featureinfodock.h
    ui/docks/coordinatedock.cpp
    ui/docks/coordinatedock.h
    ui/docks/layersdock.cpp
    ui/docks/layersdock.h
    ui/docks/browserdock.cpp
    ui/docks/browserdock.h
    ui/docks/roadmapdock.cpp
    ui/docks/roadmapdock.h
    ui/docks/eventlogmodel.cpp
    ui/docks/eventlogmodel.h
    ui/docks/eventlogdock.cpp
    ui/docks/eventlogdock.h
    ui/docks/topologyissuemodel.cpp
    ui/docks/topologyissuemodel.h
    ui/docks/topologydock.cpp
    ui/docks/topologydock.h
    ui/docks/qualitydashboarddock.cpp
    ui/docks/qualitydashboarddock.h
)

target_link_libraries(osm_workbench PRIVATE osm_core Qt6::Widgets)

# 让 ui/ 内部可以写 "appcontroller.h" / "ui/theme.h" 这类短路径
target_include_directories(osm_workbench PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})

# [改动] 新增：Windows 下链接 psapi 系统库，用于测量进程内存占用（GetProcessMemoryInfo）
#               dwmapi 用于把窗口标题栏切换成深色（DwmSetWindowAttribute）
#               shell32 提供 SHChangeNotify，注册 .osmwp 关联后通知外壳刷新
if(WIN32)
    target_link_libraries(osm_workbench PRIVATE psapi dwmapi shell32)
endif()

# 中文翻译。RESOURCE_PREFIX 必须显式写死为 "/i18n"——main.cpp 按
# ":/i18n/osm_workbench_<locale>" 加载，去掉 QML 模块后默认前缀可能变化，
# 一旦不匹配程序照常运行、界面静默退回英文，属于很难发现的回归。
# Qt >= 6.7 defers this call through EVAL, which misparses paths containing
# parentheses. Process the already-created targets immediately instead.
# Older Qt versions already process this call immediately.
set(_osm_translation_options)
if(Qt6_VERSION VERSION_GREATER_EQUAL "6.7")
    list(APPEND _osm_translation_options IMMEDIATE_CALL)
endif()
qt_add_translations(osm_workbench
    ${_osm_translation_options}
    TS_FILES "${CMAKE_SOURCE_DIR}/resources/osm_workbench_zh_CN.ts"
    RESOURCE_PREFIX "/i18n"
)

# 构建期把 Qt / GEOS / SQLite / SpatiaLite 运行库拷到 exe 同目录（见顶层 CMakeLists）
if(WIN32)
    osm_deploy_runtime_dlls(osm_workbench)
endif()
