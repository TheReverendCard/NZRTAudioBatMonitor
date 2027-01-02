@echo off
setlocal
cd /d "%~dp0"
set "BASE=%USERPROFILE%\Documents\Bat\Firmware\GUARD6\20261119T042916Z\Source"
if not "%~1"=="" set "BASE=%~f1"
if not exist "%BASE%\nzrt\RTFeatures.h" exit /b 2
set "WD=%TEMP%\g7t-host-%RANDOM%-%RANDOM%"
mkdir "%WD%" || exit /b 1
echo Host working directory "%WD%"
where cl.exe >nul 2>&1 || call "C:\Program Files (x86)\Microsoft Visual Studio\18\BuildTools\VC\Auxiliary\Build\vcvars64.bat" >nul
if errorlevel 1 exit /b 1
for %%F in (WildlifeML.h RTFeatures.h RTOverlapReference.h RTModel.h RTPCMCodec.h WildlifeJournal.h RTJournalPolicy.h RTLogSpool.h RTFeatureControl.h GuardPolicy.h WildlifeScoring.h wav_mlp_model_parameters.h) do copy /Y "%BASE%\nzrt\%%F" "%WD%\" >nul || exit /b 1
copy /Y "..\overlay\nzrt\*.h" "%WD%\" >nul
copy /Y "..\overlay\nzrt\WildlifeML.cpp" "%WD%\" >nul
xcopy /Y /E /I "stubs" "%WD%" >nul
copy /Y "*.cpp" "%WD%\" >nul
pushd "%WD%"
for %%F in (test_tiers worker) do (
  cl.exe /nologo /std:c++17 /O2 /EHsc /fp:precise /I. %%F.cpp /Fe:%%F.exe || exit /b 1
  %%F.exe %2 || exit /b 1
)
popd
exit /b 0
