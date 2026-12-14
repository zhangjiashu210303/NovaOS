@echo off
rem Builds RUSTWEI.EXE from the freestanding Rust crate in programs\rustwei.
setlocal EnableExtensions
cd /d "%~dp0"

if not exist build mkdir build

set "CARGO=%USERPROFILE%\.cargo\bin\cargo.exe"
if not exist "%CARGO%" set "CARGO=cargo"

set "VSDIR="
if exist "C:\Program Files\Microsoft Visual Studio\18\Community\Common7\Tools\VsDevCmd.bat" set "VSDIR=C:\Program Files\Microsoft Visual Studio\18\Community\Common7\Tools"
if not defined VSDIR if exist "C:\Program Files\Microsoft Visual Studio\2022\Community\Common7\Tools\VsDevCmd.bat" set "VSDIR=C:\Program Files\Microsoft Visual Studio\2022\Community\Common7\Tools"
if not defined VSDIR if exist "C:\Program Files\Microsoft Visual Studio\2022\BuildTools\Common7\Tools\VsDevCmd.bat" set "VSDIR=C:\Program Files\Microsoft Visual Studio\2022\BuildTools\Common7\Tools"
if not defined VSDIR (
  echo Visual Studio build tools were not found.
  exit /b 1
)
call "%VSDIR%\VsDevCmd.bat" -arch=x64 -host_arch=x64 >nul

echo [1/3] building import library
lib /nologo /def:novaos.def /machine:x64 /out:build\novaos.lib
if errorlevel 1 exit /b 1

echo [2/3] cargo build (rustwei staticlib)
pushd rustwei
"%CARGO%" build --release
if errorlevel 1 ( popd & exit /b 1 )
popd

echo [3/3] linking RUSTWEI.EXE
set "LDBASE=/nologo /MACHINE:X64 /NODEFAULTLIB /FIXED:NO /DYNAMICBASE /LARGEADDRESSAWARE /INCREMENTAL:NO"
link %LDBASE% /SUBSYSTEM:CONSOLE /ENTRY:nova_start /OUT:build\RUSTWEI.EXE rustwei\target\release\rustwei.lib build\novaos.lib
if errorlevel 1 exit /b 1

echo Built build\RUSTWEI.EXE (Rust no_std + NovaOS native API)

echo [4/4] packing build\RUSTWEI.NVP
set "NVPRS=%~dp0..\tools\nvp-rs"
if exist "%NVPRS%\Cargo.toml" (
  pushd "%NVPRS%"
  "%CARGO%" run --quiet --release --bin cargo-nvp -- nvp build --manifest-path "%~dp0rustwei\Cargo.toml" -p "%~dp0build\RUSTWEI.EXE" -o "%~dp0build\RUSTWEI.NVP"
  if errorlevel 1 ( popd & exit /b 1 )
  popd
  echo Built build\RUSTWEI.NVP (cargo nvp build)
) else (
  echo Rust NVP packer not found at "%NVPRS%"; skipping RUSTWEI.NVP
)
endlocal
