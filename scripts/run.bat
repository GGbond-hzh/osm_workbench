@echo off
setlocal
REM ============================================================================
REM scripts\run.bat —— 启动图形界面
REM
REM 用法：
REM     scripts\run.bat
REM     scripts\run.bat data\sample\sample.osm       启动后直接打开该文件
REM
REM 只往 PATH 里加 Qt 的 bin，不进 MSVC 环境 —— 运行已经编译好的 exe 用不着
REM 编译器，加 vcvars 只会白白拖慢启动。缺了 Qt 的 bin 会报
REM "找不到 Qt6Cored.dll"。
REM
REM 不需要 windeployqt：本脚本和 VS Code 的 launch.json 都会带上 Qt 的 bin，
REM 只有要把程序拷给别人单独运行时才需要部署 DLL（windeployqt）。
REM
REM 注意：本文件必须保持 CRLF 换行 + GBK 编码，见 build.bat 顶部说明。
REM ============================================================================

for %%I in ("%~dp0..") do set "ROOT=%%~fI"

if not defined OSM_QT_ROOT set "OSM_QT_ROOT=C:\Qt\6.10.1\msvc2022_64"
if not exist "%OSM_QT_ROOT%\bin\Qt6Core.dll" (
    echo [错误] 在 "%OSM_QT_ROOT%\bin" 下没找到 Qt6Core.dll
    echo        若 Qt 装在别处，先 set OSM_QT_ROOT=^<实际目录^> 再运行。
    exit /b 1
)
set "PATH=%OSM_QT_ROOT%\bin;%PATH%"

REM 按「优先日常用的 Debug 增量产物」的顺序挑一个已构建的 exe
set "EXE=%ROOT%\build\ninja-debug\osm_workbench.exe"
if not exist "%EXE%" set "EXE=%ROOT%\build\ninja-release\osm_workbench.exe"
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
