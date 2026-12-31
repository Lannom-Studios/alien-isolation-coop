@echo off
REM Builds the mod, build\dxgi.dll. Its number is in the file VERSION. docs\building.md says what this needs.
REM   build.cmd         the mod
REM   build.cmd test    the same for tests that a script runs: it never opens a microphone, and the script can place the camera
setlocal
cd /d "%~dp0"
call ..\tools\vcvars.cmd || exit /b 1
set /p BUILD=<..\VERSION
set "LIBS=..\third_party"
if not exist "%LIBS%\steamworks\public\steam\steam_api.h" (
    echo The Steamworks SDK is missing in third_party\steamworks. docs\building.md says where it comes from.
    exit /b 1
)
if not exist "%LIBS%\opus\opus32.lib" python ..\tools\third_party.py || exit /b 1
if not exist "%LIBS%\rnnoise\rnnoise32.lib" python ..\tools\third_party.py || exit /b 1
set "DEFINES=/DUNICODE /D_UNICODE /D_CRT_SECURE_NO_WARNINGS /DCOOP_BUILD=%BUILD%"
if /i "%~1"=="test" set "DEFINES=%DEFINES% /DCOOP_TEST"
if not exist ..\build\obj mkdir ..\build\obj
cl /nologo /LD /O2 /EHa /MT /std:c++17 /W3 /Brepro %DEFINES% /I. ^
    /I"%LIBS%\minhook\include" /I"%LIBS%\monocypher\src" /I"%LIBS%\stb" /I"%LIBS%\ww2ogg" /I"%LIBS%\steamworks\public" ^
    /I"%LIBS%\opus\opus-1.6.1\include" /I"%LIBS%\rnnoise\rnnoise-0.1.1\include" ^
    coop.cpp "%LIBS%\minhook\src\buffer.c" "%LIBS%\minhook\src\hook.c" "%LIBS%\minhook\src\trampoline.c" ^
    "%LIBS%\minhook\src\hde\hde32.c" "%LIBS%\monocypher\src\monocypher.c" ^
    /Fo..\build\obj\ /Fe:..\build\dxgi.dll ^
    /link /Brepro /DEF:dxgi.def /LIBPATH:"%LIBS%\opus" /LIBPATH:"%LIBS%\rnnoise" user32.lib winmm.lib
if errorlevel 1 exit /b 1
echo Built build %BUILD%: build\dxgi.dll
