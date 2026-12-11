@echo off
set SCRIPT_DIR=%~dp0
set "newPath=%SCRIPT_DIR%\lib64"

set "PATH=%newPath%;%newPath%\gles_swiftshader;%newPath%\gles_angle;%newPath%\gles_angle9;%newPath%\gles_angle11;%newPath%\vulkan;%PATH%"

start /B "" "%SCRIPT_DIR%\emulator-nativeInfo.exe"  %*
