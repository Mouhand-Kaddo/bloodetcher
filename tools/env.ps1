Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'
$root = Split-Path $PSScriptRoot
$installed = Join-Path $env:LOCALAPPDATA 'Programs\blood-0.0.28\bin'
if (-not (Get-Command blood -ErrorAction SilentlyContinue) -and (Test-Path $installed)) { $env:PATH = "$installed;$env:PATH" }
if (-not (Get-Command blood -ErrorAction SilentlyContinue)) { throw 'Blood 0.0.28 is missing. Unpack its Windows release and put its bin folder on PATH.' }
$env:CCC_OVERRIDE_OPTIONS = '# +-fno-vectorize'

function Invoke-Checked([string]$program, [string[]]$words) {
    & $program @words
    if ($LASTEXITCODE -ne 0) { throw "$program $words failed with exit code $LASTEXITCODE" }
}

function Get-Member {
    $line = [regex]::Match([IO.File]::ReadAllText("$root/workspace.blood"), 'members: \[(.*)\]').Groups[1].Value
    $line -split ',' | ForEach-Object { $_.Trim().Trim('"') }
}
