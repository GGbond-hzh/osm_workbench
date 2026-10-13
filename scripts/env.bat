@echo off
REM ============================================================================
REM scripts\env.bat —— 进入本机 MSVC 环境，并把 Qt 的 bin 加进 PATH
REM
REM 用法：在别的脚本里 `call "%~dp0env.bat"`，不要直接双击运行。
REM
REM 为什么需要它：Ninja 生成器要求 PATH 里能找到 cl.exe，CMake 自己不会去
REM 定位工具链，所以用 ninja-* 预设构建必须先过这一步。Visual Studio 生成器
REM 不需要（CMake 会自己找），直接 `cmake --preset vs2022` 即可。
REM
REM 路径都可以用环境变量覆盖，换机器/换 Qt 版本时不必改本文件：
REM     set OSM_QT_ROOT=D:\Qt\6.8.0\msvc2022_64
REM ============================================================================

REM 被 build.bat / test.bat / build_cli.bat 重复调用时只做一次
if defined OSM_WB_ENV_READY exit /b 0

if not defined OSM_QT_ROOT set "OSM_QT_ROOT=C:\Qt\6.10.1\msvc2022_64"
if not defined VCVARS_DIR set "VCVARS_DIR=C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build"
if not defined VSWHERE_DIR set "VSWHERE_DIR=C:\Program Files (x86)\Microsoft Visual Studio\Installer"

REM vcvars64.bat 内部靠 vswhere.exe 定位 VS 安装，而 vswhere 只在 Installer
REM 目录下，所以这个目录必须先于调用 vcvars 进 PATH，否则会报找不到 VS。
set "PATH=%VSWHERE_DIR%;%PATH%"

if not exist "%VCVARS_DIR%\vcvars64.bat" (
    echo [错误] 找不到 "%VCVARS_DIR%\vcvars64.bat"
    echo        本机装的是 VS 2022 BuildTools 时它应在上面这个位置。
    echo        若装在别处，先 set VCVARS_DIR=^<实际目录^> 再运行。
    exit /b 1
)

REM vcvars 自己会打印一大段环境说明，这里吞掉；它设置的是当前会话的环境
call "%VCVARS_DIR%\vcvars64.bat" >nul
if errorlevel 1 (
    echo [错误] vcvars64.bat 执行失败
    exit /b 1
)

if not exist "%OSM_QT_ROOT%\bin\qmake.exe" (
    echo [错误] 在 "%OSM_QT_ROOT%" 下没找到 Qt（缺 bin\qmake.exe）
    echo        若 Qt 装在别处，先 set OSM_QT_ROOT=^<实际目录^> 再运行。
    exit /b 1
)
REM 编译时要 qmake 的路径，运行时还要 Qt6Cored.dll 等 —— 都在 bin 里
set "PATH=%OSM_QT_ROOT%\bin;%PATH%"

set "OSM_WB_ENV_READY=1"
exit /b 0
