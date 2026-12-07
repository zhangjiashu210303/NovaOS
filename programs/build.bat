@echo off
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

set "CFLAGS=/nologo /c /std:c++20 /Od /GS- /GR- /EHs-c- /Zl /W3 /utf-8 /D_CRT_SECURE_NO_WARNINGS"
set "LDBASE=/nologo /MACHINE:X64 /NODEFAULTLIB /FIXED:NO /DYNAMICBASE /LARGEADDRESSAWARE /INCREMENTAL:NO"

echo [1/6] building import library
lib /nologo /def:novaos.def /machine:x64 /out:build\novaos.lib
if errorlevel 1 exit /b 1

echo [2/6] compiling hello.cpp
cl %CFLAGS% /I. /Fobuild\hello.obj hello.cpp
if errorlevel 1 exit /b 1

echo [3/6] linking HELLO.EXE
link %LDBASE% /SUBSYSTEM:CONSOLE /ENTRY:nova_start /OUT:build\HELLO.EXE build\hello.obj build\novaos.lib
if errorlevel 1 exit /b 1

echo [4/6] compiling winapi.cpp
cl %CFLAGS% /DWIN32_LEAN_AND_MEAN /Fobuild\winapi.obj winapi.cpp
if errorlevel 1 exit /b 1

echo [5/6] linking WINAPI.EXE
link %LDBASE% /SUBSYSTEM:CONSOLE /ENTRY:mainCRTStartup /OUT:build\WINAPI.EXE build\winapi.obj kernel32.lib user32.lib
if errorlevel 1 exit /b 1

echo [6/6] done
echo Built build\HELLO.EXE and build\WINAPI.EXE
endlocal
