# ============================================================================
# CMakeLists.txt（顶层）—— 工程总入口
#
# 作用：定义工程（C++17）、查找 Qt6 组件（Core/Widgets/LinguistTools/Test/
#       ZlibPrivate），聚合 src/core、src/app、src/cli、tests 四个子目录，
#       并配置安装与 windeployqt 部署脚本。
# 思路：qt_standard_project_setup；GUI 已从 QML 改为 QtWidgets，因此不再需要
#       Qml/Quick/QuickControls2 组件，也不再需要只作用于 qt_add_qml_module
#       的 QTP0001/QTP0004 策略。前端（GUI/CLI）只依赖 osm_core，构建顺序与
#       依赖由 CMake 自动推导。
# 调用：cmake -S . -B build 的入口；用 Qt Creator 直接打开亦是此文件。
# ============================================================================

cmake_minimum_required(VERSION 3.25)
project(osm_workbench VERSION 0.1 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# Qt 位置按各自的开发环境配置：优先用 -DCMAKE_PREFIX_PATH（预设/IDE 工具链传入），
# 否则读环境变量 OSM_QT_ROOT（见 README「构建与运行」）。仓库里不保存机器绝对路径。
if(NOT CMAKE_PREFIX_PATH AND DEFINED ENV{OSM_QT_ROOT})
    file(TO_CMAKE_PATH "$ENV{OSM_QT_ROOT}" CMAKE_PREFIX_PATH)
    message(STATUS "Qt prefix from environment variable OSM_QT_ROOT: ${CMAKE_PREFIX_PATH}")
endif()

find_package(Qt6 6.5 REQUIRED COMPONENTS Core Widgets LinguistTools Test ZlibPrivate Sql)

# ---- GEOS（通用 GIS 几何模块的可选依赖）----------------------------------
# Geometry 依赖 GEOS（geos_c）。未安装时该模块退化为桩实现（几何恒为 null），
# 装好 GEOS 后重新配置即自动启用。GEOS 位置按各自环境配置（与 OSM_QT_ROOT
# 同一模式，仓库不保存机器路径）：环境变量 OSM_GEOS_ROOT 指向含
# geos-config.cmake 的目录（安装目录或自编译的 build 目录）。
if(DEFINED ENV{OSM_GEOS_ROOT})
    file(TO_CMAKE_PATH "$ENV{OSM_GEOS_ROOT}" _osm_geos_root)
    list(PREPEND CMAKE_PREFIX_PATH "${_osm_geos_root}")
    message(STATUS "GEOS prefix from environment variable OSM_GEOS_ROOT: ${_osm_geos_root}")
endif()
find_package(GEOS QUIET CONFIG)
if(NOT GEOS_FOUND)
    # 老式安装没有 CMake 配置包时的兜底：直接找头文件与库
    find_path(GEOS_INCLUDE_DIR geos_c.h)
    find_library(GEOS_C_LIBRARY NAMES geos_c)
    if(GEOS_INCLUDE_DIR AND GEOS_C_LIBRARY)
        add_library(GEOS::geos_c UNKNOWN IMPORTED)
        set_target_properties(GEOS::geos_c PROPERTIES
            IMPORTED_LOCATION "${GEOS_C_LIBRARY}"
            INTERFACE_INCLUDE_DIRECTORIES "${GEOS_INCLUDE_DIR}")
        set(GEOS_FOUND TRUE)
    endif()
endif()
set(OSM_WB_WITH_GEOS FALSE)
if(GEOS_FOUND)
    # 自编译的 GEOS 常只构建 Release：把「文件不存在的配置」的导入库/DLL
    # 路径回退指向 Release 产物（GEOS C API 的分配/释放都在库内部完成，
    # 跨 CRT 边界安全）。队友若装了完整 Debug 版 GEOS 则不受影响。
    if(WIN32)
        get_target_property(_geos_rel_implib GEOS::geos_c IMPORTED_IMPLIB_RELEASE)
        get_target_property(_geos_rel_loc GEOS::geos_c IMPORTED_LOCATION_RELEASE)
        foreach(_cfg DEBUG RELWITHDEBINFO MINSIZEREL)
            get_target_property(_geos_cfg_implib GEOS::geos_c IMPORTED_IMPLIB_${_cfg})
            if((NOT _geos_cfg_implib OR NOT EXISTS "${_geos_cfg_implib}") AND _geos_rel_implib)
                set_target_properties(GEOS::geos_c PROPERTIES
                    IMPORTED_IMPLIB_${_cfg} "${_geos_rel_implib}")
            endif()
            get_target_property(_geos_cfg_loc GEOS::geos_c IMPORTED_LOCATION_${_cfg})
            if((NOT _geos_cfg_loc OR NOT EXISTS "${_geos_cfg_loc}") AND _geos_rel_loc)
                set_target_properties(GEOS::geos_c PROPERTIES
                    IMPORTED_LOCATION_${_cfg} "${_geos_rel_loc}")
            endif()
        endforeach()
    endif()
    set(OSM_WB_WITH_GEOS TRUE)
    message(STATUS "GEOS found: geometry module enabled")
else()
    message(STATUS "GEOS not found: geometry module uses stub (install GEOS to enable)")
endif()

# ---- SQLite（可选依赖，SQLite/SpatiaLite Provider 用）----------------------
# 用原生 sqlite3 C API（Qt 的 QSQLITE 插件无法加载 SpatiaLite 扩展）。
# 位置由环境变量 OSM_SQLITE_ROOT 指向含 include/sqlite3.h 与 sqlite3.lib 的
# 目录；未设置时尝试系统路径。找不到则 SqliteDataProvider 不参与编译。
if(DEFINED ENV{OSM_SQLITE_ROOT})
    file(TO_CMAKE_PATH "$ENV{OSM_SQLITE_ROOT}" _osm_sqlite_root)
    list(PREPEND CMAKE_PREFIX_PATH "${_osm_sqlite_root}")
    message(STATUS "SQLite prefix from environment variable OSM_SQLITE_ROOT: ${_osm_sqlite_root}")
endif()
find_package(SQLite3 QUIET)
set(OSM_WB_WITH_SQLITE FALSE)
if(SQLite3_FOUND)
    set(OSM_WB_WITH_SQLITE TRUE)
    message(STATUS "SQLite found: sqlite provider enabled (${SQLite3_VERSION})")
else()
    message(STATUS "SQLite not found: sqlite provider disabled (set OSM_SQLITE_ROOT to enable)")
endif()

# SpatiaLite 扩展在运行期按名字加载（mod_spatialite.dll），不参与链接；
# 仅把目录记录给测试 PATH 用。PostgreSQL 客户端库（libpq.dll）同理。
if(DEFINED ENV{OSM_SPATIALITE_ROOT})
    file(TO_CMAKE_PATH "$ENV{OSM_SPATIALITE_ROOT}" _osm_spatialite_root)
    message(STATUS "SpatiaLite runtime directory: ${_osm_spatialite_root}")
endif()

qt_standard_project_setup()

add_subdirectory(src/core)
add_subdirectory(src/app)
add_subdirectory(src/cli)

enable_testing()
add_subdirectory(tests)

include(GNUInstallDirs)
install(TARGETS osm_workbench osm_cli
    BUNDLE  DESTINATION .
    RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
    LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR}
)
qt_generate_deploy_app_script(
    TARGET osm_workbench
    OUTPUT_SCRIPT deploy_script
    NO_UNSUPPORTED_PLATFORM_ERROR
)
install(SCRIPT ${deploy_script})
