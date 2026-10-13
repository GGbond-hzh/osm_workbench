@echo off
setlocal
REM ============================================================================
REM build_cli.bat —— 构建命令行程序 osm_cli，并可选地立即用它跑一次
REM
REM 用法：
REM     build_cli.bat                                    只构建，打印 exe 路径
REM     build_cli.bat data\sample\sample.osm --stats     构建后用它跑一遍
REM     build_cli.bat data\hubei260926\hubei-260926.osm.pbf --stats
REM
REM 说明：本文件原先写的是另一台机器的路径（D:\VS2026、C:\Users\Flinaaaa\...），
REM 换到本机后必然失败，现已改为复用 scripts\ 下的公共脚本。
REM
REM 注意：本文件必须保持 CRLF 换行 + GBK 编码，见 scripts\build.bat 顶部说明。
REM ============================================================================

set "ROOT=%~dp0"

call "%ROOT%scripts\build.bat" debug
if errorlevel 1 exit /b 1

set "EXE=%ROOT%build\ninja-debug\osm_cli.exe"
if not exist "%EXE%" (
    echo [错误] 构建结束但没生成 "%EXE%"
    exit /b 1
)

if "%~1"=="" (
    echo 已构建：%EXE%
    exit /b 0
)

REM 运行前必须再过一次 env.bat。build.bat 里有 setlocal，它设的 PATH 出了自己
REM 的作用域就还原了，而此时 osm_cli.exe 要靠 PATH 找到 Qt6Core.dll，找不到就
REM 以 0xC0000135（STATUS_DLL_NOT_FOUND）静默启动失败 —— 不打印任何错误信息，
REM 只看得到退出码，很容易误判成参数或数据的问题。
call "%ROOT%scripts\env.bat"
if errorlevel 1 exit /b 1

echo.
echo 运行 %EXE% %*
echo ---------------------------------------------------------------------------
"%EXE%" %*
set "RC=%errorlevel%"
exit /b %RC%
