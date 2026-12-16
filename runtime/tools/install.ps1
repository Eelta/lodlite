# Build the lodlite SKSE plugin and install it as the MO2 mod <MO2 instance>\mods\lodlite.
param([string]$Instance = $env:MO2_INSTANCE, [switch]$NoBuild)
$ErrorActionPreference = 'Stop'
if (-not $Instance) { Write-Error 'Pass -Instance <MO2 instance path> or set MO2_INSTANCE.'; exit 1 }
$root = Split-Path $PSScriptRoot -Parent
$mod = Join-Path $Instance 'mods\lodlite'
$plugins = Join-Path $mod 'SKSE\Plugins'
New-Item -ItemType Directory -Force $plugins | Out-Null

function Copy-Checked($src, $dstDir) {
    $name = Split-Path $src -Leaf
    Copy-Item $src $dstDir -Force
    if ((Get-FileHash $src).Hash -ne (Get-FileHash (Join-Path $dstDir $name)).Hash) { Write-Output "HASH MISMATCH: $name"; exit 1 }
    Write-Output "copied $name (hash ok)"
}

if (-not $NoBuild) {
    & cmd /c "`"$root\build.cmd`" Release" | Select-String -Pattern ' error |warning C|FAILED:' | ForEach-Object { $_.Line }
    if ($LASTEXITCODE -ne 0) { Write-Output 'BUILD FAILED'; exit 1 }
}
$out = Join-Path $root 'build\Release'
if (Get-Process SkyrimSE -ErrorAction SilentlyContinue) {
    Write-Output 'Skyrim is running: DLL not copied (restart needed).'
    exit 0
}
Copy-Checked (Join-Path $out 'lodlite.dll') $plugins
$pdb = Join-Path $out 'lodlite.pdb'
if (Test-Path $pdb) { Copy-Checked $pdb $plugins }
$iniSrc = Join-Path $root 'lodlite.ini'
$iniDst = Join-Path $plugins 'lodlite.ini'
if ((Test-Path $iniSrc) -and -not (Test-Path $iniDst)) {
    Copy-Checked $iniSrc $plugins
}
Write-Output "DEPLOYED to $mod"
