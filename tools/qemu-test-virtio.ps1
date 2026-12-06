param(
    [int]$Wait = 16,
    [int]$W = 1920,
    [int]$H = 1080,
    [string]$Shot = "build\screen-virtio.ppm"
)

$ErrorActionPreference = "Stop"
$root = Split-Path -Parent $PSScriptRoot
Set-Location $root

Stop-Process -Name qemu-system-x86_64 -Force -ErrorAction SilentlyContinue
Start-Sleep -Milliseconds 500
Remove-Item "build\serial.log" -ErrorAction SilentlyContinue

$args = @(
    '-machine','pc','-m','512M','-smp','1','-display','none','-vga','none',
    '-device',"virtio-gpu-pci,xres=$W,yres=$H",
    '-drive','if=pflash,format=raw,unit=0,readonly=on,file="C:\Program Files\qemu\share\edk2-x86_64-code.fd"',
    '-drive','if=pflash,format=raw,unit=1,file=build\edk2-vars.fd',
    '-drive','file=fat:rw:esp,format=raw,if=ide,index=0',
    '-drive','file=disk\ntfs.img,format=raw,if=ide,index=2',
    '-audiodev','none,id=snd0','-device','AC97,audiodev=snd0',
    '-serial','file:build\serial.log',
    '-monitor','tcp:127.0.0.1:4444,server,nowait'
)
Start-Process -FilePath "C:\Program Files\qemu\qemu-system-x86_64.exe" -ArgumentList $args
Start-Sleep -Seconds $Wait

$client = New-Object System.Net.Sockets.TcpClient('127.0.0.1', 4444)
$stream = $client.GetStream()
$writer = New-Object System.IO.StreamWriter($stream)
$writer.AutoFlush = $true
$writer.WriteLine("screendump $Shot")
Start-Sleep -Milliseconds 1200
$writer.WriteLine('quit')
Start-Sleep -Milliseconds 800
$client.Close()
Start-Sleep -Seconds 1

Write-Output "----- serial -----"
Get-Content "build\serial.log"
