@echo off
setlocal DisableDelayedExpansion
title Racing Rivals - Install or update
"%SystemRoot%\System32\WindowsPowerShell\v1.0\powershell.exe" -NoProfile -ExecutionPolicy Bypass -File "%~dp0Install-RacingRivals.ps1"
set "RACINGRIVALS_RESULT=%ERRORLEVEL%"
echo.
pause
exit /b %RACINGRIVALS_RESULT%
