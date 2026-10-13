@echo off
setlocal
REM ============================================================================
REM scripts\build.bat —— 一条命令配好并构建整个项目
REM
REM 用法：
REM     scripts\build.bat            构建 Debug（默认，日常开发用这个）
REM     scripts\build.bat release    构建 Release（跑性能对比用这个）
REM
REM 走 Ninja 预设，增量构建最快；Ninja 需要 cl.exe 在 PATH 里，所以先 call
REM env.bat。产物在 build\ninja-debug\ 或 build\ninja-release\。
REM
REM 想在普通终端里构建而不进 MSVC 环境，可以直接用 VS 生成器（免 vcvars）：
REM     cmake --preset vs2022 && cmake --build --preset vs2022-debug
REM
REM 注意：本文件必须保持 CRLF 换行 + GBK 编码，两者都不能被改写。
REM       cmd.exe 是按 OEM 代码页逐行读 .bat 的，换成 UTF-8 会让中文变乱码；
REM       换成 LF 换行会让 cmd 读串行、把半行文本当成命令去执行。
REM       改完请用 scripts\reencode_bat.py 重新编码，别用 sed 之类的工具。
REM ============================================================================

for %%I in ("%~dp0..") do set "ROOT=%%~fI"
set "CONFIG=%~1"
if "%CONFIG%"=="" set "CONFIG=debug"

if /i not "%CONFIG%"=="debug" if /i not "%CONFIG%"=="release" (
    echo [错误] 配置只能是 debug 或 release，收到的是 "%CONFIG%"
    exit /b 2
)

call "%~dp0env.bat"
if errorlevel 1 exit /b 1

cd /d "%ROOT%"

echo [1/2] 配置 build\ninja-%CONFIG% ...
cmake --preset ninja-%CONFIG%
if errorlevel 1 exit /b 1

echo.
echo [2/2] 构建 ...
cmake --build --preset ninja-%CONFIG%
if errorlevel 1 exit /b 1

echo.
echo 完成。可执行文件：
echo     %ROOT%\build\ninja-%CONFIG%\osm_workbench.exe
echo     %ROOT%\build\ninja-%CONFIG%\osm_cli.exe
echo 运行图形界面：scripts\run.bat   跑测试：scripts\test.bat
exit /b 0
