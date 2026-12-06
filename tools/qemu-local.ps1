param(
    [int]$Wait = 12,
    [string]$Shot = "build\screen-new.ppm",
    [switch]$Keep
)
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
Set-Location $root

Get-Process qemu-system-x86_64 -ErrorAction SilentlyContinue | Stop-Process -Force
Start-Sleep -Milliseconds 400
Remove-Item build\serial.log -ErrorAction SilentlyContinue
if (-not (Test-Path build\edk2-vars.fd)) {
    Copy-Item 'C:\Program Files\qemu\share\edk2-i386-vars.fd' build\edk2-vars.fd
}
$shotAbs = 'C:/Users/P16/Desktop/nova-shot.ppm'
$args = @(
    '-machine','pc','-m','512M','-smp','1','-display','none','-vga','std',
    '-drive','if=pflash,format=raw,unit=0,readonly=on,file="C:\Program Files\qemu\share\edk2-x86_64-code.fd"',
    '-drive','if=pflash,format=raw,unit=1,file=build\edk2-vars.fd',
    '-drive','file=fat:rw:esp,format=raw,if=ide,index=0',
    '-drive','file=disk\ntfs.img,format=raw,if=ide,index=2',
    '-audiodev','none,id=snd0','-device','AC97,audiodev=snd0',
    '-serial','file:build\serial.log',
    '-monitor','tcp:127.0.0.1:4444,server,nowait'
)
$p = Start-Process -FilePath 'C:\Program Files\qemu\qemu-system-x86_64.exe' -ArgumentList $args -PassThru
Start-Sleep -Seconds $Wait
$client = New-Object System.Net.Sockets.TcpClient('127.0.0.1', 4444)
$stream = $client.GetStream()
$writer = New-Object System.IO.StreamWriter($stream)
$writer.AutoFlush = $true
$writer.WriteLine("screendump $shotAbs")
Start-Sleep -Milliseconds 900
if (-not $Keep) { $writer.WriteLine('quit') }
Start-Sleep -Milliseconds 700
$client.Close()
if (-not $Keep) { Start-Sleep -Milliseconds 600 }
Write-Output "----- serial -----"
if (Test-Path build\serial.log) { Get-Content build\serial.log }
