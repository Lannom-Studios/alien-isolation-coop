@echo off
title Alien: Isolation co-op
cd /d "%TEMP%"
powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0coop.ps1" -Remove & pause & (goto) 2>nul
