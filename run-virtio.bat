@echo off
rem ---------------------------------------------------------------------------
rem Boot NovaOS with virtio-gpu as the primary display, i.e. the kernel really
rem drives the GPU through a virtqueue (CREATE_2D / ATTACH_BACKING / SET_SCANOUT,
rem then TRANSFER_TO_HOST_2D + RESOURCE_FLUSH on every present).
rem
rem run-test.bat keeps using the Bochs stdvga path; this one exercises the
rem virtio driver.  If the kernel cannot bring the device up it prints the
rem reason on the serial log (build\serial.log) and halts.
rem ---------------------------------------------------------------------------
setlocal
cd /d "%~dp0"
if exist build\serial.log del build\serial.log
copy /y "C:\Program Files\qemu\share\edk2-i386-vars.fd" build\edk2-vars.fd >nul
"C:\Program Files\qemu\qemu-system-x86_64.exe" -machine pc -m 512M -smp 1 -display gtk -vga none ^
 -device virtio-gpu-pci,xres=1920,yres=1080 ^
 -drive if=pflash,format=raw,unit=0,readonly=on,file="C:\Program Files\qemu\share\edk2-x86_64-code.fd" ^
 -drive if=pflash,format=raw,unit=1,file=build\edk2-vars.fd ^
 -drive file=fat:rw:esp,format=raw,if=ide,index=0 ^
 -drive file=disk\ntfs.img,format=raw,if=ide,index=2 ^
 -audiodev none,id=snd0 -device AC97,audiodev=snd0 ^
 -serial file:build\serial.log -monitor tcp:127.0.0.1:4444,server,nowait
endlocal
