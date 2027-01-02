@echo off
setlocal
set "CLI=%ProgramFiles%\Arduino IDE\resources\app\lib\backend\resources\arduino-cli.exe"
if not exist "%CLI%" exit /b 2
set "BOARD=esp32:esp32:XIAO_ESP32S3:UploadSpeed=921600,USBMode=hwcdc,CDCOnBoot=default,MSCOnBoot=default,DFUOnBoot=default,UploadMode=default,CPUFreq=240,FlashMode=qio,FlashSize=8M,PartitionScheme=default_8MB,DebugLevel=none,PSRAM=opi,LoopCore=1,EventsCore=1,EraseFlash=none,JTAGAdapter=default"
echo Checking the XIAO ESP32-S3 sketch with OPI PSRAM. No port or board required.
"%CLI%" compile --fqbn "%BOARD%" "%~dp0xiao_bat_overnight"
exit /b %errorlevel%

