@echo off
setlocal
set "out=%TEMP%\V2-BA1-%RANDOM%-%RANDOM%"
mkdir "%out%" || exit /b 1
pushd "%out%" || exit /b 1
call "C:\Program Files (x86)\Microsoft Visual Studio\18\BuildTools\VC\Auxiliary\Build\vcvars64.bat" >nul
if errorlevel 1 exit /b 1
cl.exe /EHsc /std:c++17 /W4 /nologo /D_CRT_SECURE_NO_WARNINGS /I"%~dp0." "%~dp0test_sender.cpp" /Fe:sender-test.exe
if errorlevel 1 exit /b 1
sender-test.exe
set "result=%errorlevel%"
popd
exit /b %result%
