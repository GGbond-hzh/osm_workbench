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

cmake_minimum_required(VERSION 3.19)
project(osm_workbench VERSION 0.1 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

find_package(Qt6 6.5 REQUIRED COMPONENTS Core Widgets LinguistTools Test ZlibPrivate)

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
