@echo off
py -3 "%~dp0install_combined_receiver.py" --start-now %*
if errorlevel 1 (
  pause
  exit /b 1
)
pause
