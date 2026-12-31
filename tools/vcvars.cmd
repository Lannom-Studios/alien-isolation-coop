@echo off
REM Finds Visual Studio's C++ compiler and sets it up for 32-bit programs. The other scripts call this one.
if /i "%VSCMD_ARG_TGT_ARCH%"=="x86" exit /b 0
set "COOP_VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
if not exist "%COOP_VSWHERE%" goto missing
set "COOP_VS="
for /f "usebackq delims=" %%i in (`"%COOP_VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "COOP_VS=%%i"
if not defined COOP_VS goto missing
REM (vcvarsall.bat itself calls vswhere without its path.)
set "PATH=%PATH%;%ProgramFiles(x86)%\Microsoft Visual Studio\Installer"
call "%COOP_VS%\VC\Auxiliary\Build\vcvarsall.bat" x86 >nul
exit /b %errorlevel%
:missing
echo Visual Studio 2022 or newer (or its Build Tools) with "Desktop development with C++" is needed.
exit /b 1
