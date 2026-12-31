@echo off
title Alien: Isolation co-op
cd /d "%TEMP%"
powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0coop.ps1" -Play & exit /b
