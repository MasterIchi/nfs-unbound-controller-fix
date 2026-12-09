@echo off
rem Builds NFS-Controller-Fix.exe with MSVC (Visual Studio 2019/2022 or Build Tools,
rem "Desktop development with C++" workload). No other dependencies.
setlocal
cd /d "%~dp0"

where cl >nul 2>nul
if not errorlevel 1 goto build

set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
if not exist "%VSWHERE%" goto novs
for /f "usebackq delims=" %%i in (`"%VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VSDIR=%%i"
if not defined VSDIR goto novs
call "%VSDIR%\VC\Auxiliary\Build\vcvars64.bat" >nul || exit /b 1

:build
rem Remove old copies. A running copy locks its exe: rename it aside instead,
rem and the new version closes it and deletes the file when it starts.
del /q NFS-Controller-Fix.old*.exe 2>nul
if exist NFS-Controller-Fix.exe del /q NFS-Controller-Fix.exe 2>nul
if exist NFS-Controller-Fix.exe ren NFS-Controller-Fix.exe NFS-Controller-Fix.old-%RANDOM%.exe

if not exist build mkdir build
rc /nologo /fo build\app.res src\app.rc || exit /b 1
cl /nologo /std:c++17 /utf-8 /O2 /MT /EHsc /W3 /DUNICODE /D_UNICODE /Fo:build\ ^
   src\ui.cpp src\core.cpp src\toast.cpp src\sound.cpp build\app.res ^
   /Fe:NFS-Controller-Fix.exe ^
   /link /SUBSYSTEM:WINDOWS /MANIFEST:NO || exit /b 1
echo.
echo Built NFS-Controller-Fix.exe
exit /b 0

:novs
echo Visual Studio C++ build tools not found.
exit /b 1
