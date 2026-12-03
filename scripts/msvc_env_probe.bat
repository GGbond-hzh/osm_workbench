@echo off
REM ============================================================================
REM scripts\msvc_env_probe.bat -- verify that the MSVC / Windows SDK include
REM paths are usable, and repair them when vcvars64.bat could not.
REM
REM Why this exists: vcvars64.bat locates the Windows SDK through reg.exe. Some
REM security policies block reg.exe, so vcvars "succeeds" while INCLUDE/LIB are
REM only partially set. The first compile then fails with:
REM     fatal error C1083: cannot open include file: 'stddef.h'
REM That error points at nothing useful, so detect it here and re-derive the
REM paths from the default install roots instead of relying on reg.exe.
REM
REM Called from env.bat; safe to run repeatedly (guarded by OSM_WB_ENV_PROBED).
REM ============================================================================

if defined OSM_WB_ENV_PROBED exit /b 0
set "OSM_WB_ENV_PROBED=1"

set "PROBE_SRC=%TEMP%\osm_wb_probe_%RANDOM%.c"
> "%PROBE_SRC%" echo #include ^<stddef.h^>
>> "%PROBE_SRC%" echo.
>> "%PROBE_SRC%" echo int main(void) { return 0; }

cl /nologo /E /TC "%PROBE_SRC%" >nul 2>nul
if not errorlevel 1 goto :done

echo [env] cl.exe cannot find stddef.h, repairing MSVC/SDK paths ...

REM for /d accepts a wildcard only in the last path component, so walk the
REM Visual Studio installs one level at a time. The last match wins, which is
REM the highest toolset version (version strings sort lexicographically).
set "MSVC_DIR="
for /d %%Y in ("%ProgramFiles%\Microsoft Visual Studio\2022\*") do (
    for /d %%S in ("%%~fY\VC\Tools\MSVC\*") do set "MSVC_DIR=%%~fS"
)
if not defined MSVC_DIR for /d %%Y in ("%ProgramFiles(x86)%\Microsoft Visual Studio\2022\*") do (
    for /d %%S in ("%%~fY\VC\Tools\MSVC\*") do set "MSVC_DIR=%%~fS"
)

set "SDK_INC="
for /d %%D in ("%ProgramFiles(x86)%\Windows Kits\10\Include\*") do set "SDK_INC=%%~fD"
set "SDK_LIB="
for /d %%D in ("%ProgramFiles(x86)%\Windows Kits\10\Lib\*") do set "SDK_LIB=%%~fD"

if not defined MSVC_DIR goto :fail
if not defined SDK_INC goto :fail
REM stddef.h ships with the SDK UCRT, not with the MSVC toolset.
if not exist "%SDK_INC%\ucrt\stddef.h" goto :fail

set "PATH=%MSVC_DIR%\bin\Hostx64\x64;%PATH%"
set "INCLUDE=%MSVC_DIR%\include;%SDK_INC%\ucrt;%SDK_INC%\shared;%SDK_INC%\um;%INCLUDE%"
set "LIB=%MSVC_DIR%\lib\x64;%SDK_LIB%\ucrt\x64;%SDK_LIB%\um\x64;%LIB%"

cl /nologo /E /TC "%PROBE_SRC%" >nul 2>nul
if errorlevel 1 goto :fail

echo [env] repaired: %MSVC_DIR%
goto :done

:fail
echo [env] warning: MSVC/SDK include paths are still incomplete.
echo        Install the "Desktop development with C++" workload, or run
echo        scripts\build.bat from a normal cmd window.

:done
del "%PROBE_SRC%" >nul 2>nul
exit /b 0
