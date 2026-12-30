<#
.SYNOPSIS
Runs every lint, rule and test that works on Windows. The shell scripts are checked on Linux.
#>
param([switch]$AsAdministrator)
. "$PSScriptRoot/env.ps1"
Set-Location $root
$env:PYTHONUTF8 = '1'
Invoke-Checked python @('-m', 'unittest', 'discover', '--quiet', '--start-directory', 'tools', '--pattern', 'test_*.py')
Invoke-Checked python @('tools/check_rules.py')
Invoke-Checked uvx @('--quiet', 'ruff@0.17.6', 'check', '--quiet', 'tools')
Invoke-Checked uvx @('--quiet', 'ruff@0.17.6', 'format', '--check', '--quiet', 'tools')
foreach ($script in Get-ChildItem tools -Filter *.ps1) {
    $errors = $null
    $null = [Management.Automation.Language.Parser]::ParseFile($script.FullName, [ref]$null, [ref]$errors)
    if ($errors) { throw "$($script.Name): $($errors[0].Message)" }
}
Invoke-Checked blood @('check')
Invoke-Checked blood @('lint')
& "$PSScriptRoot/test.ps1" -AsAdministrator:$AsAdministrator
if ($LASTEXITCODE -ne 0) { exit 1 }
Write-Host 'All checks passed'
