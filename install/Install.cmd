@echo off
title Alien: Isolation co-op
if not exist "%~dp0coop\coop.ps1" (
    echo Unzip the whole download into a folder first, then run Install.cmd there.
    pause
    exit /b 1
)
powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0coop\coop.ps1" -Install %*
set "RESULT=%errorlevel%"
echo.
pause
exit /b %RESULT%
