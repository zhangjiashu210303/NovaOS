@echo off
rem Builds TESTDLL.DLL and DLLTEST.EXE, the PE DLL loader regression test.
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

echo [1/3] compiling freestanding testdll.cpp
cl /nologo /c /std:c++20 /O2 /GS- /GR- /EHs-c- /Zl /W3 /utf-8 /Fobuild\testdll.obj dlltest\testdll.cpp
if errorlevel 1 exit /b 1

echo [2/3] linking TESTDLL.DLL
link /nologo /DLL /MACHINE:X64 /NODEFAULTLIB /ENTRY:DllMain /FIXED:NO /DYNAMICBASE ^
 /DEF:dlltest\testdll.def /OUT:build\TESTDLL.DLL /IMPLIB:build\testdll.lib ^
 /MAP:build\TESTDLL.map build\testdll.obj
if errorlevel 1 exit /b 1

echo [3/3] linking DLLTEST.EXE (static CRT)
cl /nologo /std:c++20 /MT /O2 /W3 /Fe:build\DLLTEST.EXE /Fobuild\dlltest.obj dlltest\dlltest.cpp ^
 build\testdll.lib kernel32.lib /link /MAP:build\DLLTEST.map
if errorlevel 1 exit /b 1

echo Built build\TESTDLL.DLL and build\DLLTEST.EXE
endlocal
