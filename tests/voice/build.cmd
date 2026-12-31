@echo off
REM Builds voicetest.exe: the voice chat without the game and without a microphone (voicetest.cpp).
setlocal
cd /d "%~dp0"
call ..\..\tools\vcvars.cmd || exit /b 1
set "LIBS=..\..\third_party"
set "OUT=..\..\build\tests"
if not exist %OUT% mkdir %OUT%
if not exist "%LIBS%\opus\opus32.lib" python ..\..\tools\third_party.py || exit /b 1
if not exist "%LIBS%\rnnoise\rnnoise32.lib" python ..\..\tools\third_party.py || exit /b 1
cl /nologo /O2 /EHa /MT /std:c++17 /W3 /D_CRT_SECURE_NO_WARNINGS /DUNICODE /D_UNICODE /I..\..\src /I"%LIBS%\minhook\include" ^
    /I"%LIBS%\monocypher\src" /I"%LIBS%\steamworks\public" /I"%LIBS%\opus\opus-1.6.1\include" /I"%LIBS%\rnnoise\rnnoise-0.1.1\include" ^
    voicetest.cpp /Fo%OUT%\ /Fe:%OUT%\voicetest.exe /link /LIBPATH:"%LIBS%\opus" /LIBPATH:"%LIBS%\rnnoise" user32.lib winmm.lib || exit /b 1
