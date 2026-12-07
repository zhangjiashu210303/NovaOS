$ErrorActionPreference = 'Stop'

Copy-Item -Force -Path 'D:\NovaOS\esp\EFI\BOOT\BOOTX64.EFI' -Destination 'F:\EFI\BOOT\'
Copy-Item -Force -Path 'D:\NovaOS\programs\build\*.EXE' -Destination 'F:\NOVAOS\'
Copy-Item -Force -Path 'D:\NovaOS\programs\build\*.DLL' -Destination 'F:\NOVAOS\'
Copy-Item -Force -Path 'D:\NovaOS\programs\*.CMD' -Destination 'F:\NOVAOS\'
Copy-Item -Force -Path 'D:\NovaOS\disk\GPU.CFG' -Destination 'F:\NOVAOS\'

Copy-Item -Force -Path 'D:\NovaOS\esp\NOVAOS\PYEDIT.EXE' -Destination 'F:\NOVAOS\'
Copy-Item -Force -Path 'D:\NovaOS\esp\NOVAOS\PYTHON.EXE' -Destination 'F:\NOVAOS\'
Copy-Item -Force -Path 'D:\NovaOS\esp\NOVAOS\PYTHON.LIB' -Destination 'F:\NOVAOS\'
Copy-Item -Force -Path 'D:\NovaOS\esp\NOVAOS\HELLO.PY' -Destination 'F:\NOVAOS\'

Get-ChildItem -Path 'F:\NOVAOS' -File |
    Where-Object { $_.Name -ne 'PROGRAMS.LST' } |
    Select-Object -ExpandProperty Name |
    Set-Content -Path 'F:\NOVAOS\PROGRAMS.LST' -Encoding Ascii

$src = (Get-FileHash 'D:\NovaOS\esp\EFI\BOOT\BOOTX64.EFI' -Algorithm SHA256).Hash
$dst = (Get-FileHash 'F:\EFI\BOOT\BOOTX64.EFI' -Algorithm SHA256).Hash
Write-Host "source SHA256: $src"
Write-Host "target SHA256: $dst"
if ($src -ne $dst) { throw 'copy verification failed' }
Write-Host 'Done. Safe to eject.'
