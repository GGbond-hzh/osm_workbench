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
REM 每个人的机器配置（仓库里不保存任何绝对路径）：
REM   OSM_QT_ROOT   必设，指向你自己的 Qt 安装目录（msvc2022_64），例如：
REM                    set OSM_QT_ROOT=D:\Qt\6.10.1\msvc2022_64
REM   VCVARS_DIR    可选，覆盖 vcvars64.bat 所在目录；默认用 vswhere 自动
REM                 探测本机 Visual Studio（Community/BuildTools/专业版均可）。
REM ============================================================================

REM 被 build.bat / test.bat / build_cli.bat 重复调用时只做一次
if defined OSM_WB_ENV_READY exit /b 0

if not defined OSM_QT_ROOT (
    echo [错误] 未设置环境变量 OSM_QT_ROOT（指向你的 Qt 安装目录）
    echo        先设置再重试，例如：
    echo            set OSM_QT_ROOT=D:\Qt\6.10.1\msvc2022_64
    exit /b 1
)
if not exist "%OSM_QT_ROOT%\bin\qmake.exe" (
    echo [错误] 在 "%OSM_QT_ROOT%" 下没找到 Qt（缺 bin\qmake.exe）
    echo        检查 OSM_QT_ROOT 是否指向 Qt 的 msvc2022_64 目录。
    exit /b 1
)

if not defined VSWHERE_DIR set "VSWHERE_DIR=C:\Program Files (x86)\Microsoft Visual Studio\Installer"
REM vswhere.exe 由 VS 安装器自带，位置与 VS 版本/版本号无关；-latest 取最新一个
REM 装了 C++ 工作负载的安装（Community / BuildTools / 专业版都能自动找到）。
if not defined VCVARS_DIR for /f "usebackq tokens=*" %%I in (`"%VSWHERE_DIR%\vswhere.exe" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath 2^>nul`) do set "VCVARS_DIR=%%I\VC\Auxiliary\Build"
if not exist "%VCVARS_DIR%\vcvars64.bat" (
    echo [错误] 找不到 vcvars64.bat（VCVARS_DIR="%VCVARS_DIR%"）
    echo        没装 Visual Studio 的 C++ 工作负载，或自动探测失败。可手动指定：
    echo            set VCVARS_DIR=^<VS 安装目录^>\VC\Auxiliary\Build
    exit /b 1
)

REM vcvars64.bat 内部靠 vswhere.exe 定位 VS 安装，而 vswhere 只在 Installer
REM 目录下，所以这个目录必须先于调用 vcvars 进 PATH，否则会报找不到 VS。
set "PATH=%VSWHERE_DIR%;%PATH%"

REM vcvars 自己会打印一大段环境说明，这里吞掉；它设置的是当前会话的环境
call "%VCVARS_DIR%\vcvars64.bat" >nul
if errorlevel 1 (
    echo [错误] vcvars64.bat 执行失败
    exit /b 1
)

REM vcvars64.bat 靠 reg.exe 定位 Windows SDK。若 reg.exe 被安全策略拦掉，
REM vcvars 会"成功"但 INCLUDE 只注入一半，首次编译报 stddef.h 找不到；
REM 这里探一次并就地补齐，正常环境不会有任何额外动作。
call "%~dp0msvc_env_probe.bat"

REM 编译时要 qmake 的路径，运行时还要 Qt6Cored.dll 等 —— 都在 bin 里
set "PATH=%OSM_QT_ROOT%\bin;%PATH%"

REM GEOS 的 DLL（自编译 build 树在 bin\Release，安装布局在 bin）。OSM_GEOS_ROOT
REM 未设置（未启用几何模块/静态链接）时跳过；目录找不到也不报错。
if defined OSM_GEOS_ROOT (
    if exist "%OSM_GEOS_ROOT%\bin\Release\geos_c.dll" (
        set "PATH=%OSM_GEOS_ROOT%\bin\Release;%PATH%"
    ) else if exist "%OSM_GEOS_ROOT%\bin\geos_c.dll" (
        set "PATH=%OSM_GEOS_ROOT%\bin;%PATH%"
    )
)

REM SQLite / SpatiaLite / PostgreSQL Provider 的运行时 DLL 目录（未设置则跳过）。
REM 追加到 PATH 末尾：前面已放入 Qt 与 GEOS，SpatiaLite 会复用项目的 geos_c.dll。
if defined OSM_SQLITE_ROOT if exist "%OSM_SQLITE_ROOT%\bin" set "PATH=%PATH%;%OSM_SQLITE_ROOT%\bin"
if defined OSM_SPATIALITE_ROOT set "PATH=%PATH%;%OSM_SPATIALITE_ROOT%"
if defined OSM_PG_ROOT if exist "%OSM_PG_ROOT%\bin" set "PATH=%PATH%;%OSM_PG_ROOT%\bin"

set "OSM_WB_ENV_READY=1"
exit /b 0
