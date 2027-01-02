@echo off
setlocal
cd /d "%~dp0"
set "PY=%LOCALAPPDATA%\Programs\Python\Python312\python.exe"
if not exist "%PY%" (
  echo Python 3.12 is required on this PC.
  pause
  exit /b 1
)
"%PY%" -B V2.py restore
set "code=%errorlevel%"
pause
exit /b %code%
