<#
.SYNOPSIS
Makes the zip, the installer, and the winget and Scoop definitions in dist/release.
.PARAMETER Compiler
ISCC.exe of Inno Setup 6 or newer. Left out, it is looked for on PATH and in Program Files.
#>
param([string]$Compiler)
Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'
$root = Split-Path (Split-Path $PSScriptRoot)
if (-not $Compiler) {
    $places = @(Get-Command ISCC.exe -ErrorAction SilentlyContinue | ForEach-Object Source)
    $places += Get-ChildItem "$env:ProgramFiles\Inno Setup *\ISCC.exe", "${env:ProgramFiles(x86)}\Inno Setup *\ISCC.exe" -ErrorAction SilentlyContinue | ForEach-Object FullName
    if (-not $places) { throw 'Inno Setup is missing. Install it, or name its ISCC.exe with -Compiler.' }
    $Compiler = $places[0]
}
$version = [regex]::Match([IO.File]::ReadAllText("$root/app/app.blood"), 'pub const VERSION: str = "(\d+\.\d+\.\d+)"').Groups[1].Value
if (-not $version) { throw 'app/app.blood has no VERSION like 1.2.3' }
$env:BLOOD_CPU = 'generic'
& "$root/tools/build.ps1"
$program = "$root/dist/windows/bloodetcher.exe"
if ((Get-Item $program).VersionInfo.ProductVersion -ne $version) { throw "app/package.blood has another version than $version" }

$release = Join-Path $root 'dist/release'
$name = "BloodEtcher-$version-windows-x64"
$folder = Join-Path $root "dist/$name"
if (Test-Path $folder) { Remove-Item -Recurse $folder }
New-Item -ItemType Directory -Force $release, "$folder/third-party" | Out-Null
Copy-Item $program, "$root/dist/windows/bloodetcher.com", "$root/LICENSE", "$root/CHANGELOG.md" $folder
Copy-Item "$root/THIRD_PARTY.md" "$folder/third-party"
$toolchain = Split-Path (Split-Path (Get-Command blood).Source)
foreach ($notice in 'LICENSE', 'THIRD-PARTY-NOTICES.md', 'UNICODE-LICENSE.txt') {
    $found = Get-ChildItem $toolchain -Recurse -Filter $notice | Select-Object -First 1
    if (-not $found) { throw "Blood's $notice is missing below $toolchain" }
    Copy-Item $found.FullName "$folder/third-party/blood-$notice"
}
Compress-Archive -Force $folder "$release/$name.zip"
& $Compiler /Qp "/DVersion=$version" "/DSource=$folder" "$PSScriptRoot/bloodetcher.iss"
if ($LASTEXITCODE -ne 0) { throw "Inno Setup failed with exit code $LASTEXITCODE" }

$sums = @{}
foreach ($file in "$name.zip", "$name-setup.exe") { $sums[$file] = (Get-FileHash "$release/$file").Hash.ToLowerInvariant() }
[IO.File]::WriteAllText("$release/SHA256SUMS-windows", (($sums.Keys | Sort-Object | ForEach-Object { "$($sums[$_])  $_`n" }) -join ''))
foreach ($kind in 'winget', 'scoop') {
    New-Item -ItemType Directory -Force "$release/$kind" | Out-Null
    foreach ($template in Get-ChildItem "$PSScriptRoot/$kind" -File) {
        $text = [IO.File]::ReadAllText($template).Replace('@VERSION@', $version).Replace('@ZIP_SHA256@', $sums["$name.zip"]).Replace('@SETUP_SHA256@', $sums["$name-setup.exe"])
        if ($text -cmatch '@[A-Z0-9_]+@') { throw "$($template.Name) still has the gap $($Matches[0])" }
        [IO.File]::WriteAllText("$release/$kind/$($template.Name)", $text)
    }
}
Write-Host "Made $release"
