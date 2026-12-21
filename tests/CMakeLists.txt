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

# 样式模型（app::LayerStyle）：mapscene/maprenderer 都引用它，凡是直接编译
# 这两个文件的测试目标都得带上同一份实现，否则链接期才会报缺符号。
set(OSM_APP_LAYERSTYLE ${CMAKE_SOURCE_DIR}/src/app/layerstyle.cpp)

foreach(test_name tst_osmdiff tst_qualityscore tst_pbfparser tst_model tst_xmlparser tst_io tst_navformat tst_stats tst_topology tst_cleaner tst_attributeclean tst_featureid tst_fields tst_feature tst_crs tst_coordinate_transform tst_datasourceuri tst_memoryprovider tst_providerregistry tst_postgresprovider tst_projectfile)
    qt_add_executable(${test_name} ${test_name}.cpp)
    target_link_libraries(${test_name} PRIVATE osm_core Qt6::Test)
    add_test(NAME ${test_name} COMMAND ${test_name})
endforeach()
if(WIN32)
    target_link_libraries(tst_osmdiff PRIVATE psapi)
endif()

add_dependencies(tst_qualityscore osm_cli)

qt_add_executable(tst_qualityevidence tst_qualityevidence.cpp)
target_link_libraries(tst_qualityevidence PRIVATE osm_core Qt6::Test)
target_compile_definitions(tst_qualityevidence PRIVATE EVIDENCE_SAMPLE_PATH="${CMAKE_SOURCE_DIR}/data/sample/quality-evidence")
add_dependencies(tst_qualityevidence osm_cli)
add_test(NAME tst_qualityevidence COMMAND tst_qualityevidence)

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

# 坐标转换冒烟：天安门 WGS84 → GCJ02 的参考值由独立实现算出，
# 同时校验偏移量量级（约 554.7 m）；投影冒烟校验 EPSG:3857 的已知值
add_test(NAME cli_coord_smoke
         COMMAND osm_cli --coord wgs84:gcj02 --point 116.3912757,39.9062170)
set_tests_properties(cli_coord_smoke PROPERTIES
    PASS_REGULAR_EXPRESSION "116.39751671,39.90761821;554.66")
add_test(NAME cli_projection_smoke
         COMMAND osm_cli --project to3857 --point 116.3912757,39.9062170)
set_tests_properties(cli_projection_smoke PROPERTIES
    PASS_REGULAR_EXPRESSION "12956617.5437,4852323.3338")

# 图层批量冒烟：--input 走的是解析器 + 全节点遍历，与点表模式是两条代码路径。
# 样例文件 4 个节点全在北京，偏移量应落在 554.9–555.0 m
add_test(NAME cli_coord_layer_smoke
         COMMAND osm_cli --input ${CMAKE_SOURCE_DIR}/data/sample/sample.osm
                 --coord wgs84:gcj02 --csv ${CMAKE_BINARY_DIR}/coord_layer_smoke.csv)
set_tests_properties(cli_coord_layer_smoke PROPERTIES
    PASS_REGULAR_EXPRESSION "节点 4 个，偏移 554.9–555.0 m")

# 自动清洗冒烟：样例数据的三类问题各一处（确认断链 1、孤立节点 1、重复组 1），
# 清洗后应当全部消失，只留下「待确认」的合法尽头路——这些数字是照着几何关系
# 手工核对过的硬指标，任何一项对不上都说明清洗或检查的口径被改动了
add_test(NAME cli_clean_smoke
         COMMAND osm_cli ${CMAKE_SOURCE_DIR}/data/sample/topology_sample.osm --clean)
set_tests_properties(cli_clean_smoke PROPERTIES
    PASS_REGULAR_EXPRESSION
        "自动清洗: 孤立节点 -1、重复节点 -1（1 组）、悬挂端点接上 1（并入既有节点 0）、删除退化路径 0;清洗后复检: 悬挂边 1（确认断链 0）、孤立节点 0、重复节点组 0")

# 导航格式冒烟：样例含 1 条 highway way 与 1 个 amenity POI，验证 CLI
# 与核心格式读取器连接后输出的计数和 .osmnav 文件都真实存在。
set(CLI_NAV_SMOKE_OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/cli_nav_smoke.osmnav")
add_test(NAME cli_nav_smoke
         COMMAND osm_cli ${CMAKE_SOURCE_DIR}/data/sample/sample.osm --nav ${CLI_NAV_SMOKE_OUTPUT})
set_tests_properties(cli_nav_smoke PROPERTIES
    PASS_REGULAR_EXPRESSION "导航数据已写入:.*路网 1、POI 1")

add_test(NAME cli_export_path_conflicts
    COMMAND ${CMAKE_COMMAND}
        -DCLI=$<TARGET_FILE:osm_cli>
        -DSAMPLE=${CMAKE_SOURCE_DIR}/data/sample/sample.osm
        -DCASE_DIR=${CMAKE_CURRENT_BINARY_DIR}/cli_export_path_conflicts
        -P ${CMAKE_CURRENT_SOURCE_DIR}/cli_export_path_conflicts.cmake)

# tst_exportworker 直接编译 app 侧的 ExportWorker 实现
qt_add_executable(tst_exportworker
    tst_exportworker.cpp
    ${CMAKE_SOURCE_DIR}/src/app/exportworker.cpp
)
target_include_directories(tst_exportworker PRIVATE ${CMAKE_SOURCE_DIR}/src/app)
target_link_libraries(tst_exportworker PRIVATE osm_core Qt6::Test)
target_compile_definitions(tst_exportworker PRIVATE
    SAMPLE_OSM_PATH="${CMAKE_SOURCE_DIR}/data/sample/sample.osm")

# 多图层批处理：直接同步运行工作对象，覆盖跨文件汇总、清洗、投影与产物写出。
qt_add_executable(tst_batchprocess
    tst_batchprocess.cpp
    ${CMAKE_SOURCE_DIR}/src/app/batchprocessworker.cpp
)
target_include_directories(tst_batchprocess PRIVATE ${CMAKE_SOURCE_DIR}/src/app)
target_link_libraries(tst_batchprocess PRIVATE osm_core Qt6::Test)
target_compile_definitions(tst_batchprocess PRIVATE
    SAMPLE_OSM_PATH="${CMAKE_SOURCE_DIR}/data/sample/sample.osm"
    TOPOLOGY_SAMPLE_PATH="${CMAKE_SOURCE_DIR}/data/sample/topology_sample.osm")
if(WIN32)
    target_link_libraries(tst_batchprocess PRIVATE psapi)
endif()
add_test(NAME tst_batchprocess COMMAND tst_batchprocess)

qt_add_executable(tst_batchprocessdialog
    tst_batchprocessdialog.cpp
    ${CMAKE_SOURCE_DIR}/src/app/batchprocessworker.cpp
    ${CMAKE_SOURCE_DIR}/src/app/ui/dialogs/batchprocessdialog.cpp
)
target_include_directories(tst_batchprocessdialog PRIVATE ${CMAKE_SOURCE_DIR}/src/app)
target_link_libraries(tst_batchprocessdialog PRIVATE osm_core Qt6::Test Qt6::Widgets)
target_compile_definitions(tst_batchprocessdialog PRIVATE
    SAMPLE_OSM_PATH="${CMAKE_SOURCE_DIR}/data/sample/sample.osm"
    TOPOLOGY_SAMPLE_PATH="${CMAKE_SOURCE_DIR}/data/sample/topology_sample.osm")
if(WIN32)
    target_link_libraries(tst_batchprocessdialog PRIVATE psapi)
endif()
add_test(NAME tst_batchprocessdialog COMMAND tst_batchprocessdialog -platform offscreen)

# 编辑模型：撤销补丁、粘贴请求与三类删除都是纯函数，直接编译 app 侧实现，
# 不需要控制器或界面（右键菜单背后就是这几个函数）。
qt_add_executable(tst_editmodel
    tst_editmodel.cpp
    ${CMAKE_SOURCE_DIR}/src/app/editmodel.cpp
)
target_include_directories(tst_editmodel PRIVATE ${CMAKE_SOURCE_DIR}/src/app)
target_link_libraries(tst_editmodel PRIVATE osm_core Qt6::Test)
add_test(NAME tst_editmodel COMMAND tst_editmodel)

# 地物预设：解析、几何筛选、反查打分与标签合并都是纯函数；内置 JSON 通过
# presets.qrc 编进测试目标（AUTORCC），因此测试不依赖源码目录的相对路径。
qt_add_executable(tst_presetcatalog
    tst_presetcatalog.cpp
    ${CMAKE_SOURCE_DIR}/src/app/preset/presetcatalog.cpp
    ${CMAKE_SOURCE_DIR}/resources/presets/presets.qrc
)
set_property(TARGET tst_presetcatalog PROPERTY AUTORCC ON)
target_include_directories(tst_presetcatalog PRIVATE ${CMAKE_SOURCE_DIR}/src/app)
target_link_libraries(tst_presetcatalog PRIVATE osm_core Qt6::Test)
add_test(NAME tst_presetcatalog COMMAND tst_presetcatalog)

# 属性栏交互：用假 PresetTarget 驱动，不牵整份 OsmData；需要 Widgets 与
# ThemeManager（取类别色），因此也编 thememanager.cpp 并链 dwmapi。
qt_add_executable(tst_presetbar
    tst_presetbar.cpp
    ${CMAKE_SOURCE_DIR}/src/app/ui/widgets/presetbar.cpp
    ${CMAKE_SOURCE_DIR}/src/app/preset/presetcatalog.cpp
    ${CMAKE_SOURCE_DIR}/src/app/layerstyle.cpp
    ${CMAKE_SOURCE_DIR}/src/app/ui/theme.cpp
    ${CMAKE_SOURCE_DIR}/src/app/ui/thememanager.cpp
    ${CMAKE_SOURCE_DIR}/resources/presets/presets.qrc
)
set_property(TARGET tst_presetbar PROPERTY AUTORCC ON)
target_include_directories(tst_presetbar PRIVATE ${CMAKE_SOURCE_DIR}/src/app)
target_link_libraries(tst_presetbar PRIVATE osm_core Qt6::Test Qt6::Widgets)
if(WIN32)
    target_link_libraries(tst_presetbar PRIVATE dwmapi)
endif()
add_test(NAME tst_presetbar COMMAND tst_presetbar -platform offscreen)

# 查找要素的检索层：只编 featuresearch.cpp，场景在测试里手工构造，
# 不牵扯解析与渲染。MapScene 里带 QPainterPath，所以链 Qt6::Gui。
qt_add_executable(tst_featuresearch
    tst_featuresearch.cpp
    ${CMAKE_SOURCE_DIR}/src/app/featuresearch.cpp
)
target_include_directories(tst_featuresearch PRIVATE ${CMAKE_SOURCE_DIR}/src/app)
target_link_libraries(tst_featuresearch PRIVATE osm_core Qt6::Test Qt6::Gui)
add_test(NAME tst_featuresearch COMMAND tst_featuresearch -platform offscreen)

# 画布右上角的查找栏：纯控件契约（发信号、计数、贴边），结果集归主窗口。
qt_add_executable(tst_searchbar
    tst_searchbar.cpp
    ${CMAKE_SOURCE_DIR}/src/app/ui/widgets/searchbar.cpp
)
target_include_directories(tst_searchbar PRIVATE ${CMAKE_SOURCE_DIR}/src/app)
target_link_libraries(tst_searchbar PRIVATE osm_core Qt6::Test Qt6::Widgets)
if(WIN32)
    target_link_libraries(tst_searchbar PRIVATE dwmapi)
endif()
add_test(NAME tst_searchbar COMMAND tst_searchbar -platform offscreen)

# 功能目录的运行期追加与冻结（插件机制的进程内基础）：只编 featurecatalog.cpp，
# 不牵界面。FeatureSpec 里的 QKeySequence 属于 QtGui，因此链 Qt6::Gui。
qt_add_executable(tst_featurecatalog
    tst_featurecatalog.cpp
    ${CMAKE_SOURCE_DIR}/src/app/ui/featurecatalog.cpp
)
target_include_directories(tst_featurecatalog PRIVATE ${CMAKE_SOURCE_DIR}/src/app)
target_link_libraries(tst_featurecatalog PRIVATE osm_core Qt6::Test Qt6::Gui)
add_test(NAME tst_featurecatalog COMMAND tst_featurecatalog -platform offscreen)

# 插件 ABI：BuildKey 的比较语义与 IPlugin 接口可实现性。
# 只依赖 QtCore——这个用例本身就在守"core::plugin 不得引入 QtGui"这条线。
qt_add_executable(tst_pluginabi tst_pluginabi.cpp)
target_link_libraries(tst_pluginabi PRIVATE osm_core Qt6::Test)
add_test(NAME tst_pluginabi COMMAND tst_pluginabi)

# 插件加载链路：直接编译 app 侧的 PluginManager（不牵界面）。
# 插件 DLL 由独立的插件工程构建，目录通过环境变量 OSM_WB_TEST_PLUGIN_DIR 传入；
# 未设置时用例 QSKIP——仓库里不保存本机路径。
qt_add_executable(tst_pluginhost
    tst_pluginhost.cpp
    ${CMAKE_SOURCE_DIR}/src/app/plugin/pluginmanager.cpp
)
target_include_directories(tst_pluginhost PRIVATE ${CMAKE_SOURCE_DIR}/src/app)
target_link_libraries(tst_pluginhost PRIVATE osm_core Qt6::Test)
add_test(NAME tst_pluginhost COMMAND tst_pluginhost)

# 标注引擎：直接编译 app 侧实现。字体度量需要 QGuiApplication，测试 main 里
# 设 QT_QPA_PLATFORM=offscreen，因此不需要真实显示环境。
qt_add_executable(tst_labelengine
    tst_labelengine.cpp
    ${CMAKE_SOURCE_DIR}/src/app/labelmodel.cpp
    ${CMAKE_SOURCE_DIR}/src/app/labelplacer.cpp
    ${CMAKE_SOURCE_DIR}/src/app/mapscene.cpp
    ${OSM_APP_LAYERSTYLE}
    ${CMAKE_SOURCE_DIR}/src/app/mapindex.cpp
)
target_include_directories(tst_labelengine PRIVATE ${CMAKE_SOURCE_DIR}/src/app)
target_link_libraries(tst_labelengine PRIVATE osm_core Qt6::Test Qt6::Gui)
add_test(NAME tst_labelengine COMMAND tst_labelengine)
add_test(NAME tst_exportworker COMMAND tst_exportworker)

qt_add_executable(tst_mapcanvas
    ${CMAKE_SOURCE_DIR}/src/app/ui/docks/featureinfodock.cpp
    tst_mapcanvas.cpp
    ${CMAKE_SOURCE_DIR}/src/app/parseworker.cpp
    ${CMAKE_SOURCE_DIR}/src/app/mapscene.cpp
    ${OSM_APP_LAYERSTYLE}
    ${CMAKE_SOURCE_DIR}/src/app/mapindex.cpp
    ${CMAKE_SOURCE_DIR}/src/app/maprenderer.cpp
    ${CMAKE_SOURCE_DIR}/src/app/mapoverview.cpp
    ${CMAKE_SOURCE_DIR}/src/app/labelmodel.cpp
    ${CMAKE_SOURCE_DIR}/src/app/labelplacer.cpp
    ${CMAKE_SOURCE_DIR}/src/app/databasetable.cpp
    ${CMAKE_SOURCE_DIR}/src/app/ui/widgets/mapcanvaswidget.cpp
    ${CMAKE_SOURCE_DIR}/src/app/browser/browserdrag.cpp
    ${CMAKE_SOURCE_DIR}/src/app/ui/theme.cpp
    ${CMAKE_SOURCE_DIR}/src/app/ui/thememanager.cpp
)
target_include_directories(tst_mapcanvas PRIVATE ${CMAKE_SOURCE_DIR}/src/app)
target_link_libraries(tst_mapcanvas PRIVATE osm_core Qt6::Test Qt6::Widgets)
target_compile_definitions(tst_mapcanvas PRIVATE SAMPLE_OSM_PATH="${CMAKE_SOURCE_DIR}/data/sample/sample.osm")
if(WIN32)
    target_link_libraries(tst_mapcanvas PRIVATE psapi dwmapi)
endif()
add_test(NAME tst_mapcanvas COMMAND tst_mapcanvas -platform offscreen)

qt_add_executable(tst_layers
    ${CMAKE_SOURCE_DIR}/src/app/ui/docks/qualitydashboarddock.cpp
    ${CMAKE_SOURCE_DIR}/src/app/ui/widgets/qualitycharts.cpp
    tst_layers.cpp
    ${CMAKE_SOURCE_DIR}/src/app/editing.cpp
    ${CMAKE_SOURCE_DIR}/src/app/editmodel.cpp
    ${CMAKE_SOURCE_DIR}/src/app/appcontroller.cpp
    ${CMAKE_SOURCE_DIR}/src/app/allchecksworker.cpp
    ${CMAKE_SOURCE_DIR}/src/app/attributeworker.cpp
    ${CMAKE_SOURCE_DIR}/src/app/filelayers.cpp
    ${CMAKE_SOURCE_DIR}/src/app/ui/featurecatalog.cpp
    ${CMAKE_SOURCE_DIR}/src/app/ui/docks/allchecksdock.cpp
    ${CMAKE_SOURCE_DIR}/src/app/parseworker.cpp
    ${CMAKE_SOURCE_DIR}/src/app/exportworker.cpp
    ${CMAKE_SOURCE_DIR}/src/app/reprojectworker.cpp
    ${CMAKE_SOURCE_DIR}/src/app/layerexportworker.cpp
    ${CMAKE_SOURCE_DIR}/src/app/topologyworker.cpp
    ${CMAKE_SOURCE_DIR}/src/app/cleanworker.cpp
    ${CMAKE_SOURCE_DIR}/src/app/tagcountmodel.cpp
    ${CMAKE_SOURCE_DIR}/src/app/databasetable.cpp
    ${CMAKE_SOURCE_DIR}/src/app/vectorlayers.cpp
    ${CMAKE_SOURCE_DIR}/src/app/mapscene.cpp
    ${OSM_APP_LAYERSTYLE}
    ${CMAKE_SOURCE_DIR}/src/app/mapindex.cpp
    ${CMAKE_SOURCE_DIR}/src/app/maprenderer.cpp
    ${CMAKE_SOURCE_DIR}/src/app/mapoverview.cpp
    ${CMAKE_SOURCE_DIR}/src/app/labelmodel.cpp
    ${CMAKE_SOURCE_DIR}/src/app/labelplacer.cpp
    ${CMAKE_SOURCE_DIR}/src/app/ui/widgets/mapcanvaswidget.cpp
    ${CMAKE_SOURCE_DIR}/src/app/browser/browserdrag.cpp
    ${CMAKE_SOURCE_DIR}/src/app/ui/docks/layersdock.cpp
    ${CMAKE_SOURCE_DIR}/src/app/ui/icons.cpp
    ${CMAKE_SOURCE_DIR}/src/app/ui/theme.cpp
    ${CMAKE_SOURCE_DIR}/src/app/ui/thememanager.cpp
    ${CMAKE_SOURCE_DIR}/src/app/plugin/apppluginhost.cpp
)
target_include_directories(tst_layers PRIVATE ${CMAKE_SOURCE_DIR}/src/app)
target_link_libraries(tst_layers PRIVATE osm_core Qt6::Test Qt6::Widgets)
if(OSM_WB_WITH_SQLITE)
    # 插件读数据库图层的用例要自己建 SpatiaLite 库（没有运行时用例内部 QSKIP）
    target_link_libraries(tst_layers PRIVATE SQLite3::SQLite3)
    target_compile_definitions(tst_layers PRIVATE OSM_WB_TEST_SQLITE=1)
endif()
if(WIN32)
    target_link_libraries(tst_layers PRIVATE psapi dwmapi)
endif()
add_test(NAME tst_layers COMMAND tst_layers -platform offscreen)

# 图层样式：核心是样式模型与工程持久化（不需要界面），最后一条用例离屏构建
# 属性对话框并截图，因此一并编译主题与对话框实现。
qt_add_executable(tst_layerstyle
    tst_layerstyle.cpp
    ${CMAKE_SOURCE_DIR}/src/app/layerstyle.cpp
    ${CMAKE_SOURCE_DIR}/src/app/ui/dialogs/layerpropertiesdialog.cpp
    ${CMAKE_SOURCE_DIR}/src/app/ui/theme.cpp
    ${CMAKE_SOURCE_DIR}/src/app/ui/thememanager.cpp
)
target_include_directories(tst_layerstyle PRIVATE ${CMAKE_SOURCE_DIR}/src/app)
target_link_libraries(tst_layerstyle PRIVATE osm_core Qt6::Test Qt6::Widgets)
if(WIN32)
    # thememanager 会用 DwmSetWindowAttribute 给标题栏着深色，测试同样要链接
    target_link_libraries(tst_layerstyle PRIVATE dwmapi)
endif()
add_test(NAME tst_layerstyle COMMAND tst_layerstyle -platform offscreen)

# Exercise project restoration and real window actions with the same GUI sources.
# Omit main.cpp and generated resource/translation sources; tests own QApplication.
get_target_property(_osm_gui_sources osm_workbench SOURCES)
set(_osm_workflow_sources)
foreach(_source IN LISTS _osm_gui_sources)
    if(_source MATCHES "\\.cpp$" AND NOT _source STREQUAL "main.cpp" AND NOT IS_ABSOLUTE "${_source}")
        list(APPEND _osm_workflow_sources "${CMAKE_SOURCE_DIR}/src/app/${_source}")
    endif()
endforeach()
qt_add_executable(tst_projectworkflow tst_projectworkflow.cpp ${_osm_workflow_sources})
# 地物预设资源：上面只从 osm_workbench 的 SOURCES 里收 .cpp，.qrc 被过滤掉了。
# 不补这一行，工作流测试里的属性栏会是空列表，和真实程序的行为不一致。
set_property(TARGET tst_projectworkflow APPEND PROPERTY
             SOURCES "${CMAKE_SOURCE_DIR}/resources/presets/presets.qrc")
set_property(TARGET tst_projectworkflow PROPERTY AUTORCC ON)
target_include_directories(tst_projectworkflow PRIVATE ${CMAKE_SOURCE_DIR}/src/app)
target_link_libraries(tst_projectworkflow PRIVATE osm_core Qt6::Test Qt6::Widgets Qt6::Network)
target_compile_definitions(tst_projectworkflow PRIVATE
    EVIDENCE_SAMPLE_PATH="${CMAKE_SOURCE_DIR}/data/sample/quality-evidence"
    TOPOLOGY_SAMPLE_PATH="${CMAKE_SOURCE_DIR}/data/sample/topology_sample.osm")
if(WIN32)
    target_link_libraries(tst_projectworkflow PRIVATE psapi dwmapi shell32)
endif()
add_dependencies(tst_projectworkflow osm_workbench)
add_test(NAME tst_projectworkflow COMMAND tst_projectworkflow -platform offscreen)
add_library(mcp_fixture MODULE mcp_fixture.cpp)
set_target_properties(mcp_fixture PROPERTIES AUTOMOC ON
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/test-mcp-plugins"
    LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/test-mcp-plugins")
target_link_libraries(mcp_fixture PRIVATE osm_core Qt6::Core)
add_dependencies(tst_projectworkflow mcp_fixture)
add_test(NAME tst_mcp_plugin COMMAND tst_projectworkflow -platform offscreen genericMcpPlugin)
set_tests_properties(tst_mcp_plugin PROPERTIES
    ENVIRONMENT "OSM_TEST_MCP_MODULES=$<TARGET_FILE_DIR:mcp_fixture>" TIMEOUT 35)
set(OSM_AGENT_TEST_PLUGIN_DIR "" CACHE PATH "Trusted directory containing the demo and spatial test DLLs")
if(WIN32 AND OSM_AGENT_TEST_PLUGIN_DIR)
    add_test(NAME tst_agent_external COMMAND tst_projectworkflow -platform offscreen agentExternalPlugins)
    set_tests_properties(tst_agent_external PROPERTIES TIMEOUT 45)
endif()
set_tests_properties(tst_projectworkflow PROPERTIES TIMEOUT 90)

# 作业4 用户体验：快捷键清单/冲突、用户手册内容与导出、主题三模式、对话框离屏构建。
# 手册正文以 qrc 编入测试目标，与 GUI 使用同一份资源。
qt_add_executable(tst_userexperience
    tst_userexperience.cpp
    ${CMAKE_SOURCE_DIR}/src/app/ui/usermanual.cpp
    ${CMAKE_SOURCE_DIR}/src/app/ui/shortcutregistry.cpp
    ${CMAKE_SOURCE_DIR}/src/app/ui/featurecatalog.cpp
    ${CMAKE_SOURCE_DIR}/src/app/ui/theme.cpp
    ${CMAKE_SOURCE_DIR}/src/app/ui/thememanager.cpp
    ${CMAKE_SOURCE_DIR}/src/app/ui/dialogs/usermanualdialog.cpp
    ${CMAKE_SOURCE_DIR}/src/app/ui/dialogs/shortcutsdialog.cpp
)
qt_add_resources(tst_userexperience "user_manual_test"
    PREFIX "/docs"
    BASE "${CMAKE_SOURCE_DIR}/docs"
    FILES "${CMAKE_SOURCE_DIR}/docs/user-manual.md"
          "${CMAKE_SOURCE_DIR}/docs/images/guide.png"
          "${CMAKE_SOURCE_DIR}/docs/images/main-window.png"
          "${CMAKE_SOURCE_DIR}/docs/images/manual-viewer.png"
          "${CMAKE_SOURCE_DIR}/docs/images/theme-dark.png"
)
target_include_directories(tst_userexperience PRIVATE ${CMAKE_SOURCE_DIR}/src/app)
target_link_libraries(tst_userexperience PRIVATE osm_core Qt6::Test Qt6::Widgets)
if(WIN32)
    target_link_libraries(tst_userexperience PRIVATE dwmapi)
endif()
add_test(NAME tst_userexperience COMMAND tst_userexperience -platform offscreen)

qt_add_executable(tst_attributes
    tst_attributes.cpp
    ${CMAKE_SOURCE_DIR}/src/app/attributeworker.cpp
    ${CMAKE_SOURCE_DIR}/src/app/ui/docks/attributedock.cpp
)
target_include_directories(tst_attributes PRIVATE ${CMAKE_SOURCE_DIR}/src/app)
target_link_libraries(tst_attributes PRIVATE osm_core Qt6::Test Qt6::Widgets)
add_test(NAME tst_attributes COMMAND tst_attributes -platform offscreen)

qt_add_executable(tst_qualitydashboard
    tst_qualitydashboard.cpp
    ${CMAKE_SOURCE_DIR}/src/app/ui/widgets/qualitycharts.cpp
    ${CMAKE_SOURCE_DIR}/src/app/ui/theme.cpp
    ${CMAKE_SOURCE_DIR}/src/app/ui/thememanager.cpp
)
target_include_directories(tst_qualitydashboard PRIVATE ${CMAKE_SOURCE_DIR}/src/app)
target_link_libraries(tst_qualitydashboard PRIVATE osm_core Qt6::Test Qt6::Widgets)
if(WIN32)
    target_link_libraries(tst_qualitydashboard PRIVATE dwmapi)
endif()
add_test(NAME tst_qualitydashboard COMMAND tst_qualitydashboard -platform offscreen)

qt_add_executable(tst_browser
    tst_browser.cpp
    ${CMAKE_SOURCE_DIR}/src/app/browser/browserdrag.cpp
    ${CMAKE_SOURCE_DIR}/src/app/browser/browserfiletypes.cpp
    ${CMAKE_SOURCE_DIR}/src/app/browser/browsersettings.cpp
    ${CMAKE_SOURCE_DIR}/src/app/browser/browserworker.cpp
    ${CMAKE_SOURCE_DIR}/src/app/databasetable.cpp
    ${CMAKE_SOURCE_DIR}/src/app/vectorlayers.cpp
    ${CMAKE_SOURCE_DIR}/src/app/mapscene.cpp
    ${OSM_APP_LAYERSTYLE}
    ${CMAKE_SOURCE_DIR}/src/app/mapindex.cpp
    ${CMAKE_SOURCE_DIR}/src/app/labelmodel.cpp
    ${CMAKE_SOURCE_DIR}/src/app/ui/docks/browserdock.cpp
    ${CMAKE_SOURCE_DIR}/src/app/ui/dialogs/postgresconnectiondialog.cpp
    ${CMAKE_SOURCE_DIR}/src/app/ui/dialogs/sqlconsoledialog.cpp
    ${CMAKE_SOURCE_DIR}/src/app/ui/dialogs/newtabledialog.cpp
    ${CMAKE_SOURCE_DIR}/src/app/ui/icons.cpp
    ${CMAKE_SOURCE_DIR}/src/app/ui/theme.cpp
    ${CMAKE_SOURCE_DIR}/src/app/ui/thememanager.cpp)
target_include_directories(tst_browser PRIVATE ${CMAKE_SOURCE_DIR}/src/app)
target_link_libraries(tst_browser PRIVATE osm_core Qt6::Test Qt6::Widgets)
if(WIN32)
    target_link_libraries(tst_browser PRIVATE psapi dwmapi)
endif()
add_test(NAME tst_browser COMMAND tst_browser -platform offscreen)

qt_add_executable(tst_browsersettings
    tst_browsersettings.cpp
    ${CMAKE_SOURCE_DIR}/src/app/browser/browsersettings.cpp)
target_include_directories(tst_browsersettings PRIVATE ${CMAKE_SOURCE_DIR}/src/app)
target_link_libraries(tst_browsersettings PRIVATE Qt6::Test)
add_test(NAME tst_browsersettings COMMAND tst_browsersettings)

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

    qt_add_executable(tst_sqlitecatalog tst_sqlitecatalog.cpp)
    target_link_libraries(tst_sqlitecatalog PRIVATE osm_core Qt6::Test SQLite3::SQLite3)
    add_test(NAME tst_sqlitecatalog COMMAND tst_sqlitecatalog)

    qt_add_executable(tst_browserworker
        tst_browserworker.cpp
        ${CMAKE_SOURCE_DIR}/src/app/browser/browserworker.cpp
        ${CMAKE_SOURCE_DIR}/src/app/databasetable.cpp
        ${CMAKE_SOURCE_DIR}/src/app/vectorlayers.cpp
        ${CMAKE_SOURCE_DIR}/src/app/mapscene.cpp
        ${OSM_APP_LAYERSTYLE}
        ${CMAKE_SOURCE_DIR}/src/app/mapindex.cpp
        ${CMAKE_SOURCE_DIR}/src/app/labelmodel.cpp)
    target_include_directories(tst_browserworker PRIVATE ${CMAKE_SOURCE_DIR}/src/app)
    target_link_libraries(tst_browserworker PRIVATE osm_core Qt6::Test Qt6::Gui SQLite3::SQLite3)
    add_test(NAME tst_browserworker COMMAND tst_browserworker)

    # SQL 会话：脚本拆分 + 执行 + 建表（空间表用例需要 mod_spatialite）
    qt_add_executable(tst_sqlsession tst_sqlsession.cpp)
    target_link_libraries(tst_sqlsession PRIVATE osm_core Qt6::Test SQLite3::SQLite3)
    add_test(NAME tst_sqlsession COMMAND tst_sqlsession)

    # 数据库表 → MapScene：坐标系/几何类型白名单、WKB 解码、端到端导入
    qt_add_executable(tst_vectorlayers
        tst_vectorlayers.cpp
        ${CMAKE_SOURCE_DIR}/src/app/databasetable.cpp
        ${CMAKE_SOURCE_DIR}/src/app/vectorlayers.cpp
        ${CMAKE_SOURCE_DIR}/src/app/mapscene.cpp
        ${OSM_APP_LAYERSTYLE}
        ${CMAKE_SOURCE_DIR}/src/app/mapindex.cpp
        ${CMAKE_SOURCE_DIR}/src/app/labelmodel.cpp)
    target_include_directories(tst_vectorlayers PRIVATE ${CMAKE_SOURCE_DIR}/src/app)
    target_link_libraries(tst_vectorlayers PRIVATE osm_core Qt6::Test Qt6::Gui SQLite3::SQLite3)
    add_test(NAME tst_vectorlayers COMMAND tst_vectorlayers)
endif()

qt_add_executable(tst_postgrescatalog tst_postgrescatalog.cpp)
target_link_libraries(tst_postgrescatalog PRIVATE osm_core Qt6::Test)
add_test(NAME tst_postgrescatalog COMMAND tst_postgrescatalog)

# Windows 下测试进程启动时需要 Qt 的 DLL，找不到就报 0xC0000135（STATUS_DLL_
# NOT_FOUND）。把本次配置实际找到的 Qt bin 目录注入每个测试进程的 PATH，
# 这样无论用哪种生成器/IDE，直接 `ctest --preset ...` 都能跑，不必先手动进
# MSVC 环境或调用 scripts\env.bat。
if(WIN32)
    get_property(_osm_all_tests DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}" PROPERTY TESTS)

    # 顺序即 DLL 解析优先级：Qt → GEOS → SQLite → SpatiaLite → PostgreSQL。
    # GEOS 放在 SpatiaLite 目录之前，让 mod_spatialite 复用项目已加载的
    # geos_c.dll；sqlite3.dll 优先取 OSM_SQLITE_ROOT\bin（与头文件同源）。
    # osm_core 现在是 DLL：测试进程启动时同样要能找到它（生成器不同，
    # 产物目录也不同，所以显式把它的目录排在最前面）。
    set(_osm_path "$<TARGET_FILE_DIR:osm_core>;$<TARGET_FILE_DIR:Qt6::Core>")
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
    get_target_property(_osm_qt_core Qt6::Core LOCATION)
    get_filename_component(_osm_qt_bin "${_osm_qt_core}" DIRECTORY)
    get_filename_component(_osm_qt_root "${_osm_qt_bin}" DIRECTORY)
    set_tests_properties(${_osm_all_tests} PROPERTIES
        ENVIRONMENT "PATH=${_osm_path_escaped};QT_QPA_PLATFORM_PLUGIN_PATH=${_osm_qt_root}/plugins/platforms;QT_QPA_FONTDIR=$ENV{WINDIR}/Fonts")
endif()

set_property(TEST tst_projectworkflow APPEND PROPERTY ENVIRONMENT "OSM_AGENT_TEST_PLUGIN_DIR=" "OSM_AGENT_FIXTURE=")
if(TEST tst_agent_external)
    set_property(TEST tst_agent_external APPEND PROPERTY ENVIRONMENT
        "OSM_AGENT_TEST_PLUGIN_DIR=${OSM_AGENT_TEST_PLUGIN_DIR}" "OSM_AGENT_FIXTURE=")
endif()

# 临时开发工具：把地图渲染成 PNG，目视检查标注效果。
qt_add_executable(label_preview
    labelpreview.cpp
    ${CMAKE_SOURCE_DIR}/src/app/labelmodel.cpp
    ${CMAKE_SOURCE_DIR}/src/app/labelplacer.cpp
    ${CMAKE_SOURCE_DIR}/src/app/mapscene.cpp
    ${OSM_APP_LAYERSTYLE}
    ${CMAKE_SOURCE_DIR}/src/app/mapindex.cpp
    ${CMAKE_SOURCE_DIR}/src/app/maprenderer.cpp
    ${CMAKE_SOURCE_DIR}/src/app/mapoverview.cpp
)
target_include_directories(label_preview PRIVATE ${CMAKE_SOURCE_DIR}/src/app)
target_link_libraries(label_preview PRIVATE osm_core Qt6::Gui)

# Repeatable rendering/query timings; deliberately excluded from CTest.
qt_add_executable(map_benchmark mapbenchmark.cpp
    ${CMAKE_SOURCE_DIR}/src/app/mapscene.cpp
    ${OSM_APP_LAYERSTYLE}
    ${CMAKE_SOURCE_DIR}/src/app/mapindex.cpp
    ${CMAKE_SOURCE_DIR}/src/app/maprenderer.cpp
    ${CMAKE_SOURCE_DIR}/src/app/mapoverview.cpp
    ${CMAKE_SOURCE_DIR}/src/app/labelmodel.cpp
    ${CMAKE_SOURCE_DIR}/src/app/labelplacer.cpp)
target_include_directories(map_benchmark PRIVATE ${CMAKE_SOURCE_DIR}/src/app)
target_link_libraries(map_benchmark PRIVATE osm_core Qt6::Gui)
