@echo off
setlocal
REM ============================================================================
REM scripts\test.bat —— 构建并跑全部单元测试 + CLI 冒烟测试
REM
REM 用法：scripts\test.bat
REM
REM 先走一遍 build.bat，所以从干净的工作区直接跑也不会撞上「构建目录不存在」。
REM 测试程序自己也要装 Qt 的 DLL，所以这里再过一次 env.bat 把 Qt 的 bin 带上
REM （build.bat 里有 setlocal，它设的环境出了自己的作用域就没了）。
REM ============================================================================

for %%I in ("%~dp0..") do set "ROOT=%%~fI"

call "%~dp0build.bat" debug
if errorlevel 1 (
    echo [错误] 构建失败，测试中止
    exit /b 1
)

call "%~dp0env.bat"
if errorlevel 1 exit /b 1

cd /d "%ROOT%"

echo.
echo 运行测试 ...
ctest --preset ninja-debug
if errorlevel 1 (
    echo.
    echo [失败] 有测试没通过，完整输出见上方
    exit /b 1
)

echo.
echo 全部测试通过
exit /b 0
