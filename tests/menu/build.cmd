@echo off
REM Builds menutest.exe: the Multiplayer pages with a stand-in for the game's menu (menutest.cpp).
setlocal
cd /d "%~dp0"
call ..\..\tools\vcvars.cmd || exit /b 1
set "LIBS=..\..\third_party"
set "OUT=..\..\build\tests"
if not exist %OUT% mkdir %OUT%
cl /nologo /O2 /EHa /MT /std:c++17 /W3 /D_CRT_SECURE_NO_WARNINGS /DUNICODE /D_UNICODE /I..\..\src /I"%LIBS%\monocypher\src" ^
    /I"%LIBS%\minhook\include" /I"%LIBS%\steamworks\public" menutest.cpp "%LIBS%\monocypher\src\monocypher.c" ^
    "%LIBS%\minhook\src\buffer.c" "%LIBS%\minhook\src\hook.c" "%LIBS%\minhook\src\trampoline.c" "%LIBS%\minhook\src\hde\hde32.c" ^
    /Fo%OUT%\ /Fe:%OUT%\menutest.exe user32.lib winmm.lib || exit /b 1
