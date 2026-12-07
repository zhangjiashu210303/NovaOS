param(
    [string]$Label = "NOVAOS",
    [string]$Source = ""
)

$ErrorActionPreference = "Stop"

if (-not $Source) {
    $Source = Join-Path (Split-Path -Parent $PSScriptRoot) "esp"
}
$efi = Join-Path $Source "EFI\BOOT\BOOTX64.EFI"
if (-not (Test-Path $efi)) {
    throw "BOOTX64.EFI not found under $Source (run build.bat first)"
}

# The ESP is the FAT32 partition labelled NOVAOS.  Drive letters move around,
# so look it up by volume label and filesystem instead of hard-coding F:.
# Get-Volume can hide "System" type partitions, so fall back to Win32_LogicalDisk.
$vol = Get-Volume -ErrorAction SilentlyContinue |
       Where-Object { $_.FileSystemLabel -eq $Label -and $_.FileSystem -eq "FAT32" } |
       Select-Object -First 1

$driveLetter = $null
if ($vol) {
    $driveLetter = $vol.DriveLetter
} else {
    $ld = Get-CimInstance Win32_LogicalDisk -ErrorAction SilentlyContinue |
          Where-Object {
              $_.VolumeName -eq $Label -and $_.FileSystem -eq "FAT32"
          } | Select-Object -First 1
    if ($ld) {
        $driveLetter = $ld.DeviceID.Substring(0, 1)
    }
}

if (-not $driveLetter) {
    throw "No FAT32 volume labelled '$Label'. Plug in the NovaOS USB stick, or run tools\usb-write.ps1 once to create it."
}

$dest = "${driveLetter}:\"
Write-Host "Updating ESP ${driveLetter}: ($Label, FAT32)"

$target = Join-Path $dest "EFI\BOOT"
New-Item -ItemType Directory -Force -Path $target | Out-Null
Copy-Item -Path $efi -Destination (Join-Path $target "BOOTX64.EFI") -Force

# Programs and GPU.CFG are preloaded by the kernel before ExitBootServices, so
# `run`, `ls` and `cat` work on real hardware without an NTFS volume.
$root = Split-Path -Parent $PSScriptRoot
$appDest = Join-Path $dest "NOVAOS"
New-Item -ItemType Directory -Force -Path $appDest | Out-Null
$patterns = @(
    (Join-Path $root "programs\build\*.EXE"),
    (Join-Path $root "programs\build\*.exe"),
    (Join-Path $root "programs\build\*.DLL"),
    (Join-Path $root "programs\build\*.dll"),
    (Join-Path $root "programs\*.CMD"),
    (Join-Path $root "programs\*.cmd"),
    (Join-Path $root "apps\*.EXE"),
    (Join-Path $root "esp\NOVAOS\*.EXE"),
    (Join-Path $root "esp\NOVAOS\*.LIB"),
    (Join-Path $root "esp\NOVAOS\*.PY"),
    (Join-Path $root "disk\GPU.CFG")
)
$copied = 0
$names = New-Object System.Collections.Generic.List[string]
foreach ($pat in $patterns) {
    Get-ChildItem -Path $pat -File -ErrorAction SilentlyContinue | ForEach-Object {
        Copy-Item -Path $_.FullName -Destination (Join-Path $appDest $_.Name) -Force
        if (-not $names.Contains($_.Name)) { $names.Add($_.Name) }
        Write-Host "  + NOVAOS\$($_.Name) ($($_.Length) bytes)"
        $copied++
    }
}
# The kernel reads this list and preloads each file before ExitBootServices.
# Build it from what is actually on the ESP so it can never drift from the
# copied files.
$lst = Join-Path $appDest "PROGRAMS.LST"
$names = Get-ChildItem -Path $appDest -File |
         Where-Object { $_.Name -ne "PROGRAMS.LST" } |
         Sort-Object Name |
         ForEach-Object { $_.Name }
Set-Content -Path $lst -Value ($names -join "`r`n") -Encoding ASCII
Write-Host "Preloaded $copied program/config file(s) into \NOVAOS"

$srcHash = (Get-FileHash $efi -Algorithm SHA256).Hash
$dstHash = (Get-FileHash (Join-Path $target "BOOTX64.EFI") -Algorithm SHA256).Hash
Write-Host "source SHA256: $srcHash"
Write-Host "target SHA256: $dstHash"
if ($srcHash -ne $dstHash) {
    throw "copy verification failed"
}
Write-Host "Done. Safe to eject and boot."
