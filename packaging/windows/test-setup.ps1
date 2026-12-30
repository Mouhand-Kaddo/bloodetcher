<#
.SYNOPSIS
Installs the installer in dist/release without questions, starts the command, and removes it again. Only for a throwaway Windows.
#>
Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'
if ($env:GITHUB_ACTIONS -ne 'true') { throw 'This installs and removes BloodEtcher. Run it only on a throwaway runner.' }
$root = Split-Path (Split-Path $PSScriptRoot)
$setup = @(Get-Item "$root/dist/release/BloodEtcher-*-windows-x64-setup.exe")
if ($setup.Count -ne 1) { throw "dist/release has $($setup.Count) installers and not 1" }
$version = [regex]::Match($setup[0].Name, '\d+\.\d+\.\d+').Value
$folder = "$env:ProgramFiles\BloodEtcher"

function Invoke-Quietly([string]$program) {
    $done = Start-Process $program -Wait -PassThru -ArgumentList '/VERYSILENT', '/SUPPRESSMSGBOXES', '/NORESTART'
    if ($done.ExitCode -ne 0) { throw "$program failed with exit code $($done.ExitCode)" }
}

Invoke-Quietly $setup[0].FullName
$said = "$(& "$folder\bloodetcher.com" --version)"
if ($LASTEXITCODE -ne 0 -or $said -notmatch [regex]::Escape($version)) { throw "The installed command said: $said" }
Invoke-Quietly "$folder\unins000.exe"
if (Test-Path "$folder\bloodetcher.exe") { throw 'The uninstaller left the program behind' }
if ([Environment]::GetEnvironmentVariable('Path', 'Machine') -like '*\BloodEtcher*') { throw 'The uninstaller left its folder in PATH' }
Write-Host "Installed, started and removed: $said"
