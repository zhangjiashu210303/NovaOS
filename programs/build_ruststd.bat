@echo off
rem Builds RUSTSTD.EXE: a normal (dynamically linked) Rust std program for
rem x86_64-pc-windows-msvc.  The NovaOS Win32/UCRT shim supplies its imports.
setlocal EnableExtensions
cd /d "%~dp0.."

if not exist programs\build mkdir programs\build

set "CARGO=%USERPROFILE%\.cargo\bin\cargo.exe"
if not exist "%CARGO%" set "CARGO=cargo"

set "VSDIR="
if exist "C:\Program Files\Microsoft Visual Studio\18\Community\Common7\Tools\VsDevCmd.bat" set "VSDIR=C:\Program Files\Microsoft Visual Studio\18\Community\Common7\Tools"
if not defined VSDIR if exist "C:\Program Files\Microsoft Visual Studio\2022\Community\Common7\Tools\VsDevCmd.bat" set "VSDIR=C:\Program Files\Microsoft Visual Studio\2022\Community\Common7\Tools"
if not defined VSDIR if exist "C:\Program Files\Microsoft Visual Studio\2022\BuildTools\Common7\Tools\VsDevCmd.bat" set "VSDIR=C:\Program Files\Microsoft Visual Studio\2022\BuildTools\Common7\Tools"
if defined VSDIR call "%VSDIR%\VsDevCmd.bat" -arch=x64 -host_arch=x64 >nul

pushd ruststd
"%CARGO%" build --release --target x86_64-pc-windows-msvc
if errorlevel 1 ( popd & exit /b 1 )
popd

set "EXE=ruststd\target\x86_64-pc-windows-msvc\release\RUSTSTD.exe"
copy /y "%EXE%" build\RUSTSTD.EXE >nul
copy /y "%EXE%" ..\esp\NOVAOS\RUSTSTD.EXE >nul
python ..\tools\check_pe_imports.py ..\esp\NOVAOS\RUSTSTD.EXE
echo Built esp\NOVAOS\RUSTSTD.EXE
endlocal
