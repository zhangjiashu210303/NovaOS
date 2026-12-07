param([string[]]$Only = @())

# Build the freestanding Rust applications (OFFICE.EXE, PAINT.EXE and the
# original RUSTWEI.EXE) and link them as PE32+ images against the NovaOS
# import library.  MSVC environment is set directly to avoid VsDevCmd/reg.exe.
$ErrorActionPreference = 'Continue'
$root = Split-Path -Parent $PSScriptRoot
$prog = Join-Path $root 'programs'
Set-Location $prog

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

if (-not (Test-Path build)) { New-Item -ItemType Directory build | Out-Null }

Write-Host '[1/2] import library'
& lib /nologo /def:novaos.def /machine:x64 /out:build\novaos.lib
if ($LASTEXITCODE -ne 0) { throw 'lib failed' }

$CARGO = Join-Path $env:USERPROFILE '.cargo\bin\cargo.exe'
if (-not (Test-Path $CARGO)) { $CARGO = 'cargo' }

$apps = @(
    @{ dir = 'rustwei';      crate = 'rustwei'; out = 'RUSTWEI.EXE' },
    @{ dir = 'apps\office';  crate = 'office';  out = 'OFFICE.EXE'  },
    @{ dir = 'apps\paint';   crate = 'paint';   out = 'PAINT.EXE'   },
    @{ dir = 'apps\python';  crate = 'pyedit'; out = 'PYEDIT.EXE'  }
)
if ($Only.Count -gt 0) { $apps = $apps | Where-Object { $Only -contains $_.out } }

$LDBASE = @('/nologo','/MACHINE:X64','/NODEFAULTLIB','/FIXED:NO','/DYNAMICBASE',
            '/LARGEADDRESSAWARE','/INCREMENTAL:NO','/SUBSYSTEM:CONSOLE','/ENTRY:nova_start')

Write-Host '[2/2] cargo build + link'
foreach ($app in $apps) {
    Write-Host "  -> $($app.out)"
    Push-Location $app.dir
    & $CARGO build --release 2>&1 | ForEach-Object { Write-Host $_ }
    if ($LASTEXITCODE -ne 0) { Pop-Location; throw "cargo failed for $($app.crate)" }
    Pop-Location
    $libpath = Join-Path $app.dir "target\release\$($app.crate).lib"
    & link @LDBASE "/OUT:build\$($app.out)" $libpath build\novaos.lib
    if ($LASTEXITCODE -ne 0) { throw "link failed for $($app.out)" }
    $f = Get-Item "build\$($app.out)"
    Write-Host "     built $($app.out) ($($f.Length) bytes)"
}
Write-Host 'Done.'
