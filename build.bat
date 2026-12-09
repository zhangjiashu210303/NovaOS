@echo off
setlocal EnableExtensions
cd /d "%~dp0"

if not exist build mkdir build
if not exist esp\EFI\BOOT mkdir esp\EFI\BOOT

set "VSDIR="
if exist "C:\Program Files\Microsoft Visual Studio\18\Community\Common7\Tools\VsDevCmd.bat" set "VSDIR=C:\Program Files\Microsoft Visual Studio\18\Community\Common7\Tools"
if not defined VSDIR if exist "C:\Program Files\Microsoft Visual Studio\2022\Community\Common7\Tools\VsDevCmd.bat" set "VSDIR=C:\Program Files\Microsoft Visual Studio\2022\Community\Common7\Tools"
if not defined VSDIR if exist "C:\Program Files\Microsoft Visual Studio\2022\BuildTools\Common7\Tools\VsDevCmd.bat" set "VSDIR=C:\Program Files\Microsoft Visual Studio\2022\BuildTools\Common7\Tools"
if not defined VSDIR (
  echo Visual Studio build tools were not found.
  exit /b 1
)
call "%VSDIR%\VsDevCmd.bat" -arch=x64 -host_arch=x64 >nul
if errorlevel 1 exit /b 1

set "NASM=C:\Program Files\NASM\nasm.exe"
if not exist "%NASM%" set "NASM=nasm.exe"

set "CFLAGS=/nologo /c /std:c++20 /O2 /GS- /GR- /EHs-c- /Zl /W3 /wd4391 /utf-8 /D_CRT_SECURE_NO_WARNINGS"
set "LDFLAGS=/nologo /SUBSYSTEM:EFI_APPLICATION /ENTRY:EfiEntry /MACHINE:X64 /NODEFAULTLIB /OUT:build\BOOTX64.EFI /BASE:0x10000000 /INCREMENTAL:NO /MAP:build\NovaOS.map"
rem Keep this list in sync with tools/build.sh.  tools/check_sources.py
rem verifies that both scripts compile the same kernel sources.
set "SRCS=main.cpp serial.cpp format.cpp gdt.cpp idt.cpp paging.cpp heap.cpp gpu.cpp gpu_drv.cpp bootfs.cpp fs.cpp ramfs.cpp ui.cpp virtio.cpp ata.cpp ntfs.cpp exfat.cpp usb.cpp audio.cpp keyboard.cpp mouse.cpp power.cpp gfx3d.cpp tasking.cpp wm.cpp wifi_crypto.cpp wifi.cpp icons.cpp files.cpp settings.cpp startmenu.cpp d2d1.cpp drv.cpp html.cpp net.cpp shell.cpp pe.cpp dll.cpp teb.cpp win32.cpp ring.cpp nvp.cpp web.cpp cpu.cpp smp.cpp"
set "ASMS=entry.asm lowlevel.asm isr.asm wallpaper.asm"

echo [1/3] assembling NASM sources
for %%f in (%ASMS%) do (
  "%NASM%" -f win64 -o build\%%~nf.obj kernel\%%f
  if errorlevel 1 exit /b 1
)

echo [2/3] compiling C++ sources with MSVC
for %%f in (%SRCS%) do (
  cl %CFLAGS% /Fobuild\%%~nf.obj kernel\%%f
  if errorlevel 1 exit /b 1
)

echo [3/3] linking BOOTX64.EFI
link %LDFLAGS% build\entry.obj build\lowlevel.obj build\isr.obj build\wallpaper.obj build\main.obj build\serial.obj build\format.obj build\gdt.obj build\idt.obj build\paging.obj build\heap.obj build\gpu.obj build\gpu_drv.obj build\bootfs.obj build\fs.obj build\ramfs.obj build\ui.obj build\virtio.obj build\ata.obj build\ntfs.obj build\exfat.obj build\usb.obj build\audio.obj build\keyboard.obj build\mouse.obj build\power.obj build\gfx3d.obj build\tasking.obj build\wm.obj build\wifi_crypto.obj build\wifi_80211.obj build\virtio_net.obj build\wifi.obj build\icons.obj build\files.obj build\settings.obj build\startmenu.obj build\d2d1.obj build\drv.obj build\html.obj build\net.obj build\shell.obj build\pe.obj build\dll.obj build\teb.obj build\win32.obj build\ring.obj build\web.obj build\nvp.obj build\cpu.obj build\smp.obj
if errorlevel 1 exit /b 1

copy /y build\BOOTX64.EFI esp\EFI\BOOT\BOOTX64.EFI >nul
echo Built esp\EFI\BOOT\BOOTX64.EFI
endlocal
