@echo off
REM Builds and runs waittest.exe: the rule for what waits for both players, on two simulated machines (waittest.cpp).
setlocal
cd /d "%~dp0"
call ..\..\tools\vcvars.cmd || exit /b 1
set "OUT=..\..\build\tests"
if not exist %OUT% mkdir %OUT%
cl /nologo /O2 /EHa /MT /std:c++17 /W3 /D_CRT_SECURE_NO_WARNINGS /I..\..\src waittest.cpp /Fo%OUT%\ /Fe:%OUT%\waittest.exe || exit /b 1
%OUT%\waittest.exe %*
