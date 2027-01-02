@echo off
setlocal
cd /d "%~dp0"
set "TEMP=%CD%"
set "TMP=%CD%"
call "C:\Program Files (x86)\Microsoft Visual Studio\18\BuildTools\VC\Auxiliary\Build\vcvars64.bat" >nul
if errorlevel 1 exit /b 1
set "INC=%~1"
if not defined INC set "INC=%~dp0..\..\overlay\nzrt"
if not exist "%INC%\PulseMixFull.h" (
    echo Pass the path to the firmware nzrt directory.
    exit /b 2
)
cl.exe /nologo /EHsc /std:c++17 /O2 /fp:precise /I"%INC%" check_v2.cpp /Fe:check_v2.exe
