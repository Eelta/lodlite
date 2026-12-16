# Build LOD Probe and install it as the MO2 mod <MO2 instance>\mods\LOD Probe.
# The DLL only changes with the game closed; an ini edited in the mod folder is kept (new defaults go to .ini.new).
param([string]$Instance = $env:MO2_INSTANCE)
$ErrorActionPreference = 'Stop'
if (-not $Instance) { Write-Error 'Pass -Instance <MO2 instance path> or set MO2_INSTANCE.'; exit 1 }
$root = Split-Path $PSScriptRoot -Parent
$mod = Join-Path $Instance 'mods\LOD Probe'
$plugins = Join-Path $mod 'SKSE\Plugins'
New-Item -ItemType Directory -Force $plugins | Out-Null

function Copy-Checked($src, $dstDir) {
    $name = Split-Path $src -Leaf
    Copy-Item $src $dstDir -Force
    if ((Get-FileHash $src).Hash -ne (Get-FileHash (Join-Path $dstDir $name)).Hash) { Write-Output "HASH MISMATCH: $name"; exit 1 }
    Write-Output "copied $name (hash ok)"
}

& cmd /c "`"$root\build.cmd`" Release" | Select-String -Pattern ' error |FAILED:' | ForEach-Object { $_.Line }
if ($LASTEXITCODE -ne 0) { Write-Output 'BUILD FAILED'; exit 1 }
$out = Join-Path $root 'build\Release'

# The shipped ini names the probe folder as {probe}; the installed one has the real path.
$iniSrc = Join-Path $out 'LodProbe.ini'
(Get-Content (Join-Path $root 'data\LodProbe.ini') -Raw).Replace('{probe}', $root) | Set-Content $iniSrc -NoNewline
$iniDst = Join-Path $plugins 'LodProbe.ini'
$stamp = Join-Path $root 'build\installed_ini.hash'
if ((Test-Path $iniDst) -and (Test-Path $stamp) -and ((Get-FileHash $iniDst).Hash -ne (Get-Content $stamp))) {
    Copy-Item $iniSrc "$iniDst.new" -Force
    Write-Output 'ini was edited in the mod folder: kept it, new defaults written to LodProbe.ini.new'
} else {
    Copy-Checked $iniSrc $plugins
    (Get-FileHash $iniDst).Hash | Set-Content $stamp
}

if (Get-Process SkyrimSE -ErrorAction SilentlyContinue) {
    Write-Output 'Skyrim is running: DLL not copied (restart needed).'
    exit 0
}
Copy-Checked (Join-Path $out 'LodProbe.dll') $plugins
$pdb = Join-Path $out 'LodProbe.pdb'
if (Test-Path $pdb) { Copy-Checked $pdb $plugins }
Write-Output "DEPLOYED to $mod"
