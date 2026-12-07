@echo off
setlocal
echo ============================================================
echo  WARNING: This will ERASE Disk 3 (57.30 GB removable USB).
echo  Target: FAT32 volume label NOVAOS, drive letter F:
echo  Cancel with Ctrl+C if the disk number is not your USB stick.
echo ============================================================
pause

set "DP=%TEMP%\novaos-diskpart.txt"
(
  echo list disk
  echo select disk 3
  echo detail disk
  echo clean
  echo create partition primary
  echo format fs=fat32 quick label=NOVAOS
  echo assign letter=F
  echo exit
) > "%DP%"

diskpart /s "%DP%"
if errorlevel 1 goto fail

mkdir F:\EFI\BOOT 2>nul
mkdir F:\NOVAOS 2>nul

copy /Y D:\NovaOS\esp\EFI\BOOT\BOOTX64.EFI F:\EFI\BOOT\
copy /Y D:\NovaOS\programs\build\*.EXE F:\NOVAOS\
copy /Y D:\NovaOS\programs\build\*.DLL F:\NOVAOS\
copy /Y D:\NovaOS\programs\*.CMD F:\NOVAOS\
copy /Y D:\NovaOS\apps\*.EXE F:\NOVAOS\
copy /Y D:\NovaOS\disk\GPU.CFG F:\NOVAOS\
copy /Y D:\NovaOS\esp\NOVAOS\PYEDIT.EXE F:\NOVAOS\
copy /Y D:\NovaOS\esp\NOVAOS\PYTHON.EXE F:\NOVAOS\
copy /Y D:\NovaOS\esp\NOVAOS\PYTHON.LIB F:\NOVAOS\
copy /Y D:\NovaOS\esp\NOVAOS\HELLO.PY F:\NOVAOS\

dir /b F:\NOVAOS | find /v /i "PROGRAMS.LST" > "%TEMP%\novaos-programs.txt"
copy /Y "%TEMP%\novaos-programs.txt" F:\NOVAOS\PROGRAMS.LST

echo.
echo === Verification ===
certutil -hashfile D:\NovaOS\esp\EFI\BOOT\BOOTX64.EFI SHA256
certutil -hashfile F:\EFI\BOOT\BOOTX64.EFI SHA256
echo.
echo Done. Safe to eject.
goto end

:fail
echo diskpart failed. Make sure you run this as Administrator.
exit /b 1

:end
endlocal
