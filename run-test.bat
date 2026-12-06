@echo off
setlocal
cd /d "%~dp0"
if exist build\serial.log del build\serial.log
rem Always start from pristine NVRAM: a stale entry written by a previous
rem session makes OVMF stall before it reaches the boot volume.
copy /y "C:\Program Files\qemu\share\edk2-i386-vars.fd" build\edk2-vars.fd >nul
"C:\Program Files\qemu\qemu-system-x86_64.exe" -machine pc -m 512M -smp 1 -display gtk -vga std ^
 -drive if=pflash,format=raw,unit=0,readonly=on,file="C:\Program Files\qemu\share\edk2-x86_64-code.fd" ^
 -drive if=pflash,format=raw,unit=1,file=build\edk2-vars.fd ^
 -drive file=fat:rw:esp,format=raw,if=ide,index=0 ^
 -drive file=disk\ntfs.img,format=raw,if=ide,index=2 ^
 -audiodev none,id=snd0 -device AC97,audiodev=snd0 ^
 -serial file:build\serial.log -monitor tcp:127.0.0.1:4444,server,nowait
endlocal
