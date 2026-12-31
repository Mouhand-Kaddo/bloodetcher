<#
.SYNOPSIS
Runs the tests of every package, or only of the named ones, side by side.
#>
param([string[]]$Package, [switch]$AsAdministrator)
. "$PSScriptRoot/env.ps1"
Set-Location $root
$user = [Security.Principal.WindowsPrincipal][Security.Principal.WindowsIdentity]::GetCurrent()
if ($user.IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator) -and -not $AsAdministrator) {
    throw 'Tests must not be able to reach real disks. Use a normal terminal, or add -AsAdministrator.'
}
if (-not $Package) { $Package = Get-Member }
$runs = foreach ($name in $Package) {
    Start-ThreadJob -ThrottleLimit 8 -Name $name -ArgumentList $name, $root {
        param($name, $root)
        Set-Location $root
        $said = @(& blood --db "$env:LOCALAPPDATA\bloodetcher-db\$(Split-Path $root -Leaf)\$name" test "$name/" 2>&1 | ForEach-Object { "$_" })
        [pscustomobject]@{ Name = $name; Status = $LASTEXITCODE; Said = $said }
    }
}
$failed = 0
foreach ($run in $runs | Receive-Job -Wait -AutoRemoveJob) {
    Write-Host "== $($run.Name)"
    if ($run.Status -eq 0) { Write-Host $run.Said[-1] } else { $run.Said | Write-Host; $failed++ }
}
exit $failed
