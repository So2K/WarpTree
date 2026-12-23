# Builds WarpTree, the installer and the portable zip; with -Publish also creates the GitHub release.
# Usage: powershell -ExecutionPolicy Bypass -File release.ps1 [-Publish] [-Notes notes.md]
param([switch]$Publish, [string]$Notes = "")
$ErrorActionPreference = "Stop"
$root = $PSScriptRoot
$ver = (Select-String -Path "$root\src\common.h" -Pattern '#define WT_VERSION "([0-9.]+)"').Matches[0].Groups[1].Value
Write-Host "WarpTree $ver"

cmd /c "`"$root\build.bat`"" | Out-Null
if ($LASTEXITCODE -ne 0 -or -not (Test-Path "$root\build\WarpTree.exe")) { throw "build failed" }

$iscc = @("$env:LOCALAPPDATA\Programs\Inno Setup 6\ISCC.exe", "C:\Program Files (x86)\Inno Setup 6\ISCC.exe") | Where-Object { Test-Path $_ } | Select-Object -First 1
if (-not $iscc) { throw "Inno Setup 6 not found (winget install JRSoftware.InnoSetup)" }
& $iscc /Q "/DAppVersion=$ver" "$root\installer\warptree.iss"
if ($LASTEXITCODE -ne 0) { throw "installer build failed" }

$out = "$root\build\release"
$setup = "$out\WarpTree-$ver-Setup-x64.exe"
$zip = "$out\WarpTree-$ver-win64.zip"
if (Test-Path $zip) { Remove-Item $zip }
Compress-Archive -Path "$root\build\WarpTree.exe", "$root\README.md", "$root\LICENSE" -DestinationPath $zip
Get-Item $setup, $zip | Select-Object Name, Length | Format-Table -AutoSize

# the symbols of every shipped build are kept: crash reports name module + offset
Copy-Item "$root\build\WarpTree.pdb" "$out\WarpTree-$ver.pdb" -Force

if ($Publish) {
    $gh = "C:\Program Files\GitHub CLI\gh.exe"
    $args = @("release", "create", "v$ver", $setup, $zip, "--title", "WarpTree $ver")
    if ($Notes) { $args += @("--notes-file", $Notes) } else { $args += @("--generate-notes") }
    & $gh @args
}
