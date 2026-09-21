@echo off
call "D:\VS2026\VC\Auxiliary\Build\vcvars64.bat" >nul
set "PATH=D:\Qt\Tools\QtCreator\bin\jom;%PATH%"
cd /d "C:\Users\Flinaaaa\Desktop\GIS\osm_workbench-main\osm_workbench-main\build\unknown-Debug"
cmake --build . --target osm_cli
