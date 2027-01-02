@echo off
setlocal
call "C:\Program Files (x86)\Microsoft Visual Studio\18\BuildTools\VC\Auxiliary\Build\vcvars64.bat" >nul
if errorlevel 1 exit /b 1
set "py=%USERPROFILE%\AppData\Local\Programs\Python\Python312\python.exe"
pushd "%~dp0"
"%py%" -B test_delivery_source.py || exit /b 1
"%py%" -B test_day.py || exit /b 1
popd
exit /b 0

