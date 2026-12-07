param([switch]$NoRun)

# Build without VsDevCmd.bat.  VsDevCmd invokes reg.exe, which some sandboxes
# block; setting the MSVC/SDK environment directly keeps builds reproducible.
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
Set-Location $root

if (-not (Test-Path build)) { New-Item -ItemType Directory build | Out-Null }
$msvc = $null
foreach ($cand in @(
    'C:\Program Files\Microsoft Visual Studio\18\Community\VC\Tools\MSVC\14.51.36231',
    'C:\Program Files\Microsoft Visual Studio\18\Community\VC\Tools\MSVC\14.50.35717')) {
    if (Test-Path "$cand\bin\Hostx64\x64\cl.exe") { $msvc = $cand; break }
}
if (-not $msvc) {
    $dirs = Get-ChildItem 'C:\Program Files\Microsoft Visual Studio\*\VC\Tools\MSVC' -ErrorAction SilentlyContinue
    foreach ($d in $dirs) {
        if (Test-Path "$($d.FullName)\bin\Hostx64\x64\cl.exe") { $msvc = $d.FullName; break }
    }
}
if (-not $msvc) { throw 'MSVC toolchain not found' }

$sdk = 'C:\Program Files (x86)\Windows Kits\10'
$ver = (Get-ChildItem "$sdk\Include" | Sort-Object Name -Descending | Select-Object -First 1).Name
$env:PATH = "$msvc\bin\Hostx64\x64;$env:PATH"
$env:INCLUDE = "$msvc\include;$sdk\Include\$ver\ucrt;$sdk\Include\$ver\um;$sdk\Include\$ver\shared"
$env:LIB = "$msvc\lib\x64;$sdk\Lib\$ver\ucrt\x64;$sdk\Lib\$ver\um\x64"

$nasm = 'C:\Program Files\NASM\nasm.exe'
if (-not (Test-Path $nasm)) { $nasm = 'nasm.exe' }
$asms = @('entry.asm','lowlevel.asm','isr.asm','wallpaper.asm')
$srcs = @('main.cpp','serial.cpp','format.cpp','gdt.cpp','idt.cpp','paging.cpp','heap.cpp',
          'gpu.cpp','gpu_drv.cpp','bootfs.cpp','fs.cpp','ata.cpp','ntfs.cpp','audio.cpp',
          'keyboard.cpp','mouse.cpp','power.cpp','gfx3d.cpp','tasking.cpp','shell.cpp',
          'wm.cpp','wifi.cpp','icons.cpp','files.cpp','settings.cpp','startmenu.cpp','d2d1.cpp','drv.cpp','html.cpp','net.cpp','pe.cpp','win32.cpp','ramfs.cpp','virtio.cpp','ui.cpp')

Write-Host '[1/3] assembling'
foreach ($f in $asms) {
    & $nasm -f win64 "-o" "build\$($f -replace '\.asm$','.obj')" "kernel\$f"
    if ($LASTEXITCODE -ne 0) { throw "assemble failed: $f" }
}
Write-Host '[2/3] compiling'
$flags = @('/nologo','/c','/std:c++20','/O2','/GS-','/GR-','/EHs-c-','/Zl','/W3',
           '/wd4391','/wd4100','/wd4189','/utf-8','/D_CRT_SECURE_NO_WARNINGS')
foreach ($f in $srcs) {
    $obj = "build\$($f -replace '\.cpp$','.obj')"
    & cl @flags "/Fo$obj" "kernel\$f" | Out-Host
    if ($LASTEXITCODE -ne 0) { throw "compile failed: $f" }
}
Write-Host '[3/3] linking'
$objs = @('entry','lowlevel','isr','wallpaper') + ($srcs | ForEach-Object { $_ -replace '\.cpp$','' })
$objs = $objs | ForEach-Object { "build\$_.obj" }
$ldflags = @('/nologo','/SUBSYSTEM:EFI_APPLICATION','/ENTRY:EfiEntry','/MACHINE:X64',
             '/NODEFAULTLIB','/OUT:build\BOOTX64.EFI','/BASE:0x10000000',
             '/INCREMENTAL:NO','/MAP:build\NovaOS.map')
& link @ldflags @objs | Out-Host
if ($LASTEXITCODE -ne 0) { throw 'link failed' }
Copy-Item build\BOOTX64.EFI esp\EFI\BOOT\BOOTX64.EFI -Force
Write-Host 'Built esp\EFI\BOOT\BOOTX64.EFI'
