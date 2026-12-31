@echo off
REM Builds the programs that run.py uses: the two players, the lobby's menu, the telemetry edition's sender, and a local relay.
setlocal
cd /d "%~dp0"
call ..\..\tools\vcvars.cmd || exit /b 1
set "LIBS=..\..\third_party"
set "OUT=..\..\build\tests"
if not exist %OUT% mkdir %OUT%
set "COMMON=/nologo /O2 /EHa /MT /std:c++17 /W3 /D_CRT_SECURE_NO_WARNINGS /I..\..\src /I"%LIBS%\monocypher\src""
set "GAME=/DUNICODE /D_UNICODE /I"%LIBS%\minhook\include" /I"%LIBS%\steamworks\public""
set "HOOKS="%LIBS%\minhook\src\buffer.c" "%LIBS%\minhook\src\hook.c" "%LIBS%\minhook\src\trampoline.c" "%LIBS%\minhook\src\hde\hde32.c""
cl /nologo /c /O2 /MT /W3 /Fo%OUT%\monocypher.obj "%LIBS%\monocypher\src\monocypher.c" || exit /b 1
cl %COMMON% linktest.cpp %OUT%\monocypher.obj /Fo%OUT%\ /Fe:%OUT%\linktest.exe || exit /b 1
cl %COMMON% %GAME% lobbytest.cpp %OUT%\monocypher.obj %HOOKS% /Fo%OUT%\ /Fe:%OUT%\lobbytest.exe user32.lib winmm.lib || exit /b 1
if not exist %OUT%\turnserver.exe cl /nologo /O2 /MT /W0 /DJUICE_STATIC /DWIN32_LEAN_AND_MEAN /D_CRT_SECURE_NO_WARNINGS /DNOMINMAX /I"%LIBS%\libjuice\include" /I"%LIBS%\libjuice\include\juice" turnserver.c "%LIBS%\libjuice\src\*.c" /Fo%OUT%\ /Fe:%OUT%\turnserver.exe ws2_32.lib bcrypt.lib || exit /b 1
cl %COMMON% %GAME% reporttest.cpp /Fo%OUT%\ /Fe:%OUT%\reporttest.exe user32.lib winhttp.lib bcrypt.lib ws2_32.lib || exit /b 1
