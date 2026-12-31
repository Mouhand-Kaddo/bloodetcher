<#
.SYNOPSIS
Puts the tools that build.ps1 needs into a folder: Blood, LLVM and Inno Setup, each checked against a pinned checksum.
.DESCRIPTION
Made for the Windows runner of the release workflow, which brings 7-Zip and Visual Studio with the Windows SDK. It adds the tools to PATH for the steps that follow.
.PARAMETER Folder
A new folder for the tools.
#>
param([Parameter(Mandatory)][string]$Folder)
Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'
$ProgressPreference = 'SilentlyContinue'
$root = Split-Path (Split-Path $PSScriptRoot)
$blood = [regex]::Match([IO.File]::ReadAllText("$root/workspace.blood"), 'toolchain: "(\d+\.\d+\.\d+)"').Groups[1].Value
if (-not $blood) { throw 'workspace.blood has no toolchain like 1.2.3' }
$tools = @(
    @{
        Name = 'blood.zip'
        Url = "https://github.com/anomalyco/blood/releases/download/v$blood/blood-$blood-windows-x86_64.zip"
        Sum = '096ab95093b94792736121437f43f5eed7a240d14030196c126db79dd1f6aa0b'
    }
    @{
        Name = 'llvm.exe'
        Url = 'https://github.com/llvm/llvm-project/releases/download/llvmorg-20.1.8/LLVM-20.1.8-win64.exe'
        Sum = '3197846a2b19063687dd56e93e34cd941e3548d907f23a6131571321bdf9fe7b'
    }
    @{
        Name = 'inno.exe'
        Url = 'https://github.com/jrsoftware/issrc/releases/download/is-7_1_1/innosetup-7.1.1-x64.exe'
        Sum = '8a5a6711c3766a6e5fb74f280ba0e3551e719ce94538d901fdbd1f8f9920b3f0'
    }
)
New-Item -ItemType Directory $Folder | Out-Null
$Folder = (Resolve-Path $Folder).Path
foreach ($tool in $tools) {
    $file = Join-Path $Folder $tool.Name
    Invoke-WebRequest $tool.Url -OutFile $file -MaximumRetryCount 3 -RetryIntervalSec 5
    $sum = (Get-FileHash $file).Hash
    if ($sum -ne $tool.Sum) { throw "$($tool.Url) has the checksum $sum and not $($tool.Sum)" }
}

Expand-Archive "$Folder/blood.zip" "$Folder/blood"
& 7z x "$Folder/llvm.exe" "-o$Folder/llvm" -y -bso0 -bsp0
if ($LASTEXITCODE -ne 0) { throw "7-Zip failed with exit code $LASTEXITCODE" }
$inno = Start-Process "$Folder/inno.exe" -Wait -PassThru -ArgumentList '/VERYSILENT', '/SUPPRESSMSGBOXES', '/NORESTART', '/CURRENTUSER', "/DIR=`"$Folder\inno`""
if ($inno.ExitCode -ne 0) { throw "The setup of Inno Setup failed with exit code $($inno.ExitCode)" }

$places = "$Folder/blood/bin", "$Folder/llvm/bin", "$Folder/inno"
foreach ($program in 'blood/bin/blood.exe', 'llvm/bin/clang.exe', 'llvm/bin/lld-link.exe', 'inno/ISCC.exe') {
    if (-not (Test-Path "$Folder/$program")) { throw "$program is missing in $Folder" }
}
$env:PATH = ($places + $env:PATH) -join [IO.Path]::PathSeparator
if ($env:GITHUB_PATH) { Add-Content $env:GITHUB_PATH $places }
Write-Host "Ready in $Folder"
