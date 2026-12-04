@echo off
setlocal
set "batpython=%USERPROFILE%\Documents\Bat\BatDailyTool\.venv\Scripts\python.exe"
if exist "%batpython%" (
  "%batpython%" -I -S -B "%~dp0install_stitched.py" %*
) else (
  py -3 -I -S -B "%~dp0install_stitched.py" %*
)
set "rc=%ERRORLEVEL%"
if not "%BAT_DAILY_NO_PAUSE%"=="1" pause
exit /b %rc%
