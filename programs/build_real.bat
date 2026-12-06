@echo off
rem Builds REALAPP.EXE with the normal MSVC CRT (no /NODEFAULTLIB).
setlocal EnableExtensions
cd /d "%~dp0"

if not exist build mkdir build

set "VSDIR="
if exist "C:\Program Files\Microsoft Visual Studio\18\Community\Common7\Tools\VsDevCmd.bat" set "VSDIR=C:\Program Files\Microsoft Visual Studio\18\Community\Common7\Tools"
if not defined VSDIR if exist "C:\Program Files\Microsoft Visual Studio\2022\Community\Common7\Tools\VsDevCmd.bat" set "VSDIR=C:\Program Files\Microsoft Visual Studio\2022\Community\Common7\Tools"
if not defined VSDIR if exist "C:\Program Files\Microsoft Visual Studio\2022\BuildTools\Common7\Tools\VsDevCmd.bat" set "VSDIR=C:\Program Files\Microsoft Visual Studio\2022\BuildTools\Common7\Tools"
if not defined VSDIR (
  echo Visual Studio build tools were not found.
  exit /b 1
)
call "%VSDIR%\VsDevCmd.bat" -arch=x64 -host_arch=x64 >nul

rem /MT links the static CRT, so there are no ucrtbase/vcruntime DLL imports.
cl /nologo /std:c++20 /EHsc /MT /W3 /Fe:build\REALAPP.EXE /Fobuild\realapp.obj realapp.cpp user32.lib
if errorlevel 1 exit /b 1
echo Built build\REALAPP.EXE (normal static CRT + Win32 + STL)
endlocal
