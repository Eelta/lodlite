# Package a clean Nexus-ready release zip for EasyLod - lodlite.
# Usage: .\tools\package.ps1 [-NoBuild] [-Tag alpha]
param(
    [switch]$NoBuild,
    [string]$Tag = 'alpha'
)
$ErrorActionPreference = 'Stop'
$root = Split-Path $PSScriptRoot -Parent

# Read runtime version from runtime/CMakeLists.txt
$cmake = Get-Content (Join-Path $root 'runtime\CMakeLists.txt') -Raw
if ($cmake -notmatch 'project\(lodlite VERSION ([0-9]+\.[0-9]+\.[0-9]+)') {
    Write-Error 'Could not parse version from runtime/CMakeLists.txt'
}
$ver = $Matches[1]
$label = if ($Tag) { "$ver-$Tag" } else { $ver }

if (-not $NoBuild) {
    Write-Output "Building runtime ($ver)..."
    & cmd /c "`"$root\runtime\build.cmd`" Release" | Select-String -Pattern ' error |warning C|FAILED:' | ForEach-Object { $_.Line }
    if ($LASTEXITCODE -ne 0) { Write-Error 'Runtime build failed' }
    Write-Output "Building CLI..."
    & cmd /c "`"$root\build.cmd`" Release" | Select-String -Pattern ' error |FAILED:' | ForEach-Object { $_.Line }
    if ($LASTEXITCODE -ne 0) { Write-Error 'CLI build failed' }
}

$dll = Join-Path $root 'runtime\build\Release\lodlite.dll'
$ini = Join-Path $root 'runtime\lodlite.ini'
$cli = Join-Path $root 'build\Release\lodlite_cli.exe'
$py  = Join-Path $root 'mo2\lodlite\__init__.py'
$readme = Join-Path $root 'README.md'
$license = Join-Path $root 'LICENSE'

foreach ($f in @($dll, $ini, $cli, $py, $readme, $license)) {
    if (-not (Test-Path $f)) { Write-Error "Missing release artifact: $f" }
}

$releaseDir = Join-Path $root 'out\release'
$stage = Join-Path $releaseDir "EasyLod-lodlite-$label"
$zip = Join-Path $releaseDir "EasyLod-lodlite-$label.zip"

if (Test-Path $stage) { Remove-Item $stage -Recurse -Force }
if (Test-Path $zip) { Remove-Item $zip -Force }

$skseDst = Join-Path $stage '01 SKSE Plugin (Install in MO2)\SKSE\Plugins'
$mo2Dst  = Join-Path $stage '02 MO2 Plugin (Copy to MO2 plugins folder)\lodlite'
New-Item -ItemType Directory -Force $skseDst, $mo2Dst | Out-Null

Copy-Item $dll $skseDst
Copy-Item $ini $skseDst
Copy-Item $cli $mo2Dst
Copy-Item $py  $mo2Dst
Copy-Item $readme $stage
Copy-Item $license $stage

# Safety check: make sure no personal drive paths leaked into staged text files or binaries
$leaks = Select-String -Path (Get-ChildItem $stage -Recurse -Include '*.py','*.ini','*.md','*.txt') `
    -Pattern 'C:\\Users\\|[D-Z]:\\[^"''\s]*\\mods\\' -CaseSensitive:$false
if ($leaks) {
    $leaks | ForEach-Object { Write-Warning "LEAK CHECK: $($_.Path):$($_.LineNumber): $($_.Line)" }
    Write-Error 'Release staging failed path leak check!'
}
foreach ($bin in @((Join-Path $skseDst 'lodlite.dll'), (Join-Path $mo2Dst 'lodlite_cli.exe'))) {
    $ascii = [System.Text.Encoding]::ASCII.GetString([System.IO.File]::ReadAllBytes($bin))
    $binLeaks = [regex]::Matches($ascii, '[A-Za-z]:\\(?:Users|[^\\\x00-\x1f"]+\\(?:lodlite|CommonLibSSE))[^\x00-\x1f]{0,80}', 'IgnoreCase')
    if ($binLeaks.Count -gt 0) {
        $binLeaks | Select-Object -First 5 | ForEach-Object { Write-Warning "BINARY LEAK ($bin): $($_.Value)" }
        Write-Error "Release staging failed binary path leak check for $bin!"
    }
}

Compress-Archive -Path "$stage\*" -DestinationPath $zip -CompressionLevel Optimal
Remove-Item $stage -Recurse -Force

$sizeMB = [math]::Round((Get-Item $zip).Length / 1MB, 2)
$sha = (Get-FileHash $zip -Algorithm SHA256).Hash
Write-Output "PACKAGED: $zip ($sizeMB MB)"
Write-Output "SHA256:   $sha"
