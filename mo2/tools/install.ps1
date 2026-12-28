# Build lodlite_cli and install it with the MO2 plugin into <MO2 instance>\plugins\lodlite.
# MO2 loads a new plugin when it starts; an update to an installed one also needs an MO2 restart.
param([string]$Instance = $env:MO2_INSTANCE, [switch]$NoBuild)
$ErrorActionPreference = 'Stop'
if (-not $Instance) { Write-Error 'Pass -Instance <MO2 instance path> or set MO2_INSTANCE.'; exit 1 }
$root = Split-Path (Split-Path $PSScriptRoot -Parent) -Parent
$dest = Join-Path $Instance 'plugins\lodlite'
New-Item -ItemType Directory -Force $dest | Out-Null

function Copy-Checked($src, $dstDir) {
    $name = Split-Path $src -Leaf
    Copy-Item $src $dstDir -Force
    if ((Get-FileHash $src).Hash -ne (Get-FileHash (Join-Path $dstDir $name)).Hash) { Write-Output "HASH MISMATCH: $name"; exit 1 }
    Write-Output "copied $name (hash ok)"
}

if (-not $NoBuild) {
    & cmd /c "`"$root\build.cmd`" Release" | Select-String -Pattern ' error |FAILED:' | ForEach-Object { $_.Line }
    if ($LASTEXITCODE -ne 0) { Write-Output 'BUILD FAILED'; exit 1 }
}
if (Get-Process lodlite_cli -ErrorAction SilentlyContinue) { Write-Output 'lodlite_cli is running (a LOD update): not copied.'; exit 2 }
$out = Join-Path $root 'build\Release'
Copy-Checked (Join-Path $out 'lodlite_cli.exe') $dest
Copy-Checked (Join-Path $root 'mo2\lodlite\__init__.py') $dest
# Tree impostor cache (content-keyed): the CLI keeps it next to itself. Seed it once from the dev build.
$cache = Join-Path $dest 'cache\trees'
if (-not (Test-Path $cache) -and (Test-Path (Join-Path $out 'cache\trees'))) {
    robocopy (Join-Path $out 'cache\trees') $cache /E /NFL /NDL /NJH /NJS /NP | Out-Null
    if ($LASTEXITCODE -ge 8) { Write-Error "robocopy failed seeding impostor cache ($LASTEXITCODE)"; exit $LASTEXITCODE }
    Write-Output "seeded the impostor cache"
}
Write-Output "INSTALLED to $dest (restart MO2 to load it)"
exit 0  # robocopy leaves 1 (files copied) in $LASTEXITCODE
