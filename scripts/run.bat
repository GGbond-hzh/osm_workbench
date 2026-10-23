@echo off
setlocal
REM ============================================================================
REM scripts\run.bat —— 启动图形界面
REM
REM 用法：
REM     scripts\run.bat
REM     scripts\run.bat data\sample\sample.osm       启动后直接打开该文件
REM
REM 需要环境变量 OSM_QT_ROOT 指向 Qt 安装目录（每人按自己的环境设置，见 README）。
REM 只往 PATH 里加 Qt 的 bin（以及可选 GEOS 的 DLL 目录），不进 MSVC 环境 ——
REM 运行已经编译好的 exe 用不着编译器，加 vcvars 只会白白拖慢启动。缺了
REM Qt 的 bin 会报 "找不到 Qt6Cored.dll"。
REM
REM 不需要 windeployqt：本脚本和 VS Code 的 launch.json 都会带上 Qt 的 bin，
REM 只有要把程序拷给别人单独运行时才需要部署 DLL（windeployqt）。
REM
REM 注意：本文件必须保持 CRLF 换行 + GBK 编码，见 build.bat 顶部说明。
REM ============================================================================

for %%I in ("%~dp0..") do set "ROOT=%%~fI"

if not defined OSM_QT_ROOT (
    echo [错误] 未设置环境变量 OSM_QT_ROOT（指向你的 Qt 安装目录）
    echo        先设置再重试，例如：
    echo            set OSM_QT_ROOT=D:\Qt\6.10.1\msvc2022_64
    exit /b 1
)
if not exist "%OSM_QT_ROOT%\bin\Qt6Core.dll" (
    echo [错误] 在 "%OSM_QT_ROOT%\bin" 下没找到 Qt6Core.dll
    echo        检查 OSM_QT_ROOT 是否指向 Qt 的 msvc2022_64 目录。
    exit /b 1
)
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

REM 按「优先日常用的 Debug 增量产物」的顺序挑一个已构建的 exe
REM SQLite / SpatiaLite / PostgreSQL Provider 的运行时 DLL 目录（未设置则跳过）。
REM 追加到 PATH 末尾：前面已放入 Qt 与 GEOS，SpatiaLite 会复用项目的 geos_c.dll。
if defined OSM_SQLITE_ROOT if exist "%OSM_SQLITE_ROOT%\bin" set "PATH=%PATH%;%OSM_SQLITE_ROOT%\bin"
if defined OSM_SPATIALITE_ROOT set "PATH=%PATH%;%OSM_SPATIALITE_ROOT%"
if defined OSM_PG_ROOT if exist "%OSM_PG_ROOT%\bin" set "PATH=%PATH%;%OSM_PG_ROOT%\bin"

set "EXE=%ROOT%\build\ninja-debug\osm_workbench.exe"
if not exist "%EXE%" set "EXE=%ROOT%\build\ninja-release\osm_workbench.exe"
if not exist "%EXE%" set "EXE=%ROOT%\build\ninja-debug\osm_workbench.exe"
if not exist "%EXE%" set "EXE=%ROOT%\build\vs2022\Debug\osm_workbench.exe"
if not exist "%EXE%" set "EXE=%ROOT%\build\vs2022\Release\osm_workbench.exe"
if not exist "%EXE%" (
    echo [错误] 没找到已构建的 osm_workbench.exe
    echo        先运行 scripts\build.bat
    exit /b 1
)

echo 启动 %EXE%
REM 用 start 而不是直接调用：控制台立刻归还，改代码时不用等窗口关掉
if "%~1"=="" (
    start "" "%EXE%"
) else (
    start "" "%EXE%" "%~1"
)
exit /b 0
