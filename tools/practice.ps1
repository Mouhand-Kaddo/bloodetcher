<#
.SYNOPSIS
Opens the window on files in practice/ that stand in for drives.
#>
Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'
$root = Split-Path $PSScriptRoot
$folder = Join-Path $root 'practice'
New-Item -ItemType Directory -Force $folder | Out-Null
$sample = Join-Path $folder 'sample.img'
if (-not (Test-Path $sample)) {
    $bytes = [byte[]]::new(200MB)
    [Random]::new().NextBytes($bytes)
    $bytes[510] = 0x55
    $bytes[511] = 0xaa
    [IO.File]::WriteAllBytes($sample, $bytes)
}
foreach ($drive in @{ 'Red Stick' = 1GB; 'Bone Card' = 2GB; 'Marrow Disk' = 4GB; 'Too Small' = 128MB }.GetEnumerator()) {
    $file = [IO.File]::OpenWrite((Join-Path $folder "$($drive.Key).drive"))
    try { $file.SetLength($drive.Value) } finally { $file.Dispose() }
}
& (Join-Path $root 'dist\windows\bloodetcher.exe') --practice $folder $sample
