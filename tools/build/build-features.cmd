@echo off
REM Wrapper to run the feature build script from cmd.exe
set SCRIPT_DIR=%~dp0
powershell.exe -NoProfile -ExecutionPolicy Bypass -File "%SCRIPT_DIR%build-features.ps1" %*
exit /b %ERRORLEVEL%
