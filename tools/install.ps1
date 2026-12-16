# Install everything lodlite runs from: the SKSE plugin (MO2 mod "lodlite") and the MO2 plugin
# with lodlite_cli (MO2 plugins\lodlite), which updates the LOD before the game starts.
# Usage: .\tools\install.ps1 -Instance "C:\Path\To\MO2"  (or set $env:MO2_INSTANCE)
param([string]$Instance = $env:MO2_INSTANCE, [switch]$NoBuild)
$ErrorActionPreference = 'Stop'
if (-not $Instance) { Write-Error 'Pass -Instance <MO2 instance path> or set MO2_INSTANCE.'; exit 1 }
$root = Split-Path $PSScriptRoot -Parent
& (Join-Path $root 'runtime\tools\install.ps1') -Instance $Instance -NoBuild:$NoBuild
if ($LASTEXITCODE) { exit $LASTEXITCODE }
& (Join-Path $root 'mo2\tools\install.ps1') -Instance $Instance -NoBuild:$NoBuild
if ($LASTEXITCODE) { exit $LASTEXITCODE }
exit 0
