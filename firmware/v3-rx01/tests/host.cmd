@echo off
setlocal
call "C:\Program Files (x86)\Microsoft Visual Studio\18\BuildTools\VC\Auxiliary\Build\vcvars64.bat" >nul || exit /b 1
set "art=%TEMP%\v3rx-%RANDOM%"
mkdir "%art%" || exit /b 1
pushd "%art%"
cl /nologo /std:c11 /O2 /c "%~dp0..\V3MeshRX\src\ed25519\*.c" || exit /b 1
cl /nologo /std:c++17 /EHsc /O2 "%~dp0host.cpp" *.obj || exit /b 1
host.exe
exit /b %errorlevel%
