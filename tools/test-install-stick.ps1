<#
.SYNOPSIS
Makes a Windows install stick from a real ISO on a virtual disk, and compares every file on it with the ISO. Needs PowerShell 7 in an administrator terminal.
.PARAMETER Options
Choices for the stick, such as --file-system, ntfs. The checks follow --computers, --file-system and --table.
.PARAMETER Packed
The same ISO as a .gz, .xz or .zst file. The stick is then made from that, after checking that stopping and killing the program while it unpacks leaves no file behind.
.PARAMETER Apply
Also unpacks the first edition from the split parts with DISM, which needs about 20 GB and several minutes.
#>
param(
    [Parameter(Mandatory)][string]$Iso,
    [string]$Program = "$PSScriptRoot/../dist/windows/bloodetcher.com",
    [string]$Folder = (Join-Path ([IO.Path]::GetTempPath()) "bloodetcher-install-$PID"),
    [int]$Megabytes = 8192,
    [string[]]$Options = @(),
    [string]$Packed,
    [switch]$Apply
)
Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'
$Program = (Resolve-Path $Program).Path
$Iso = (Resolve-Path $Iso).Path
$source = if ($Packed) { (Resolve-Path $Packed).Path } else { $Iso }
$isNtfs = "$Options" -match '--file-system ntfs'
$isGpt = "$Options" -match '--table gpt|--computers uefi'
$cache = Join-Path $env:LOCALAPPDATA 'bloodetcher'
$isMountedHere = -not (Get-DiskImage -ImagePath $Iso).Attached
$failures = [Collections.Generic.List[string]]::new()
$clock = [Diagnostics.Stopwatch]::StartNew()

function Assert-That([bool]$isTrue, [string]$what) {
    $time = '{0,6:n1}s' -f $clock.Elapsed.TotalSeconds
    if ($isTrue) { Write-Host "ok   $time  $what" } else { Write-Host "FAIL $time  $what"; $failures.Add($what) }
}

function Get-OwnDisk {
    $disk = Get-Disk -Number (Get-DiskImage -ImagePath $file).Number
    if ($disk.BusType -ne 'File Backed Virtual' -or $disk.Location -ne $file) { throw "Disk $($disk.Number) is not $file" }
    $disk
}

function Get-Tree([string]$top) {
    $files = @{}
    $every = [IO.EnumerationOptions]@{ RecurseSubdirectories = $true; IgnoreInaccessible = $true; AttributesToSkip = 0 }
    foreach ($path in [IO.Directory]::EnumerateFiles($top, '*', $every)) { if ($path -notlike "${top}System Volume Information\*") { $files[$path.Substring($top.Length)] = $path } }
    $files
}

Add-Type -Namespace Console -Name Signals -MemberDefinition '[DllImport("kernel32.dll")] public static extern bool GenerateConsoleCtrlEvent(uint kind, uint group);'

function Get-Unpacked { @(Get-ChildItem $cache -File -Force -ErrorAction SilentlyContinue | Where-Object Name -NotIn $before) }

function Test-Interrupted([string]$how) {
    $start = [Diagnostics.ProcessStartInfo]::new($Program)
    $start.UseShellExecute = $false
    $start.CreateNewProcessGroup = $true
    $start.RedirectStandardOutput = $true
    foreach ($word in $words + '--plan' + $asked.plan.id) { $start.ArgumentList.Add($word) }
    $run = [Diagnostics.Process]::Start($start)
    $reading = $run.StandardOutput.ReadToEndAsync()
    $deadline = [DateTime]::Now.AddSeconds(30)
    while (-not (Get-Unpacked) -and [DateTime]::Now -lt $deadline) { Start-Sleep -Milliseconds 50 }
    Start-Sleep 2
    $wasThere = @(Get-Unpacked).Count -eq 1
    if ($how -eq 'killed') { $run.Kill() } else { $null = [Console.Signals]::GenerateConsoleCtrlEvent(1, $run.Id) }
    $hasEnded = $run.WaitForExit(30000)
    Start-Sleep 1
    Assert-That ($wasThere -and $hasEnded -and @(Get-Unpacked).Count -eq 0) "a program $how while unpacking leaves no file behind"
    Assert-That ((Get-OwnDisk).PartitionStyle -eq 'RAW') "a program $how while unpacking leaves the drive alone"
}

function Get-Editions([string]$image) {
    @(dism /English /Get-ImageInfo "/ImageFile:$image" | Where-Object { $_ -match '^(Index|Name|Size) : ' })
}

New-Item -ItemType Directory $Folder | Out-Null
$file = Join-Path $Folder 'stick.vhdx'
$stick = Join-Path $Folder 'stick'
$starter = Join-Path $Folder 'starter'
$applied = Join-Path $Folder 'applied'
$before = @(Get-ChildItem $cache -File -Force -ErrorAction SilentlyContinue | ForEach-Object Name)
New-Item -ItemType Directory $stick, $starter, $applied | Out-Null
try {
    $script = Join-Path $Folder 'create.txt'
    Set-Content $script "create vdisk file=`"$file`" maximum=$Megabytes type=expandable"
    diskpart /s $script | Out-Null
    Mount-DiskImage -ImagePath $file -NoDriveLetter | Out-Null
    $target = "\\.\PhysicalDrive$((Get-OwnDisk).Number)"
    $words = @('write', $source, '--to', $target, '--allow-unusual', '--no-eject', '--json') + $Options
    $asked = & $Program @words | Select-Object -Last 1 | ConvertFrom-Json
    Assert-That $asked.plan.image.windows_install_stick 'the ISO is recognised as a Windows one'
    $null = Get-OwnDisk
    if ($Packed) { Test-Interrupted 'stopped'; Test-Interrupted 'killed' }
    $result = & $Program @words --plan $asked.plan.id | Select-Object -Last 1 | ConvertFrom-Json
    Assert-That ($LASTEXITCODE -eq 0 -and $result.ok) "the stick is written and passes its audit: $($result | ConvertTo-Json -Compress -Depth 6)"
    if ($Packed) { Assert-That (@(Get-Unpacked).Count -eq 0) 'the unpacked file is gone' }
    if ($failures.Count -gt 0) { throw 'There is no stick to look at.' }

    Dismount-DiskImage -ImagePath $file | Out-Null
    $access = if ($isNtfs) { 'ReadWrite' } else { 'ReadOnly' }
    Mount-DiskImage -ImagePath $file -NoDriveLetter -Access $access | Out-Null
    $disk = Get-OwnDisk
    $partitions = @(Get-Partition -DiskNumber $disk.Number)
    $kinds = @($partitions | ForEach-Object { ($_ | Get-Volume).FileSystem } | Sort-Object)
    $wantedKinds = if ($isNtfs) { 'FAT32 NTFS' } else { 'FAT32' }
    $table = if ($isGpt) { 'GPT' } else { 'MBR' }
    Assert-That ($disk.PartitionStyle -eq $table -and "$kinds" -eq $wantedKinds) "Windows sees $kinds in a $($disk.PartitionStyle) table, wanted $wantedKinds in $table"
    $small = $partitions | Where-Object { ($_ | Get-Volume).FileSystem -eq 'FAT32' }
    $main = if ($isNtfs) { $partitions | Where-Object { ($_ | Get-Volume).FileSystem -eq 'NTFS' } } else { $small }
    if (-not $isGpt) { Assert-That ($small.IsActive) 'an old BIOS finds the partition to start' }
    foreach ($partition in $partitions) {
        $volume = $partition | Get-Volume
        chkdsk $volume.Path.TrimEnd('\') | Out-Null
        Assert-That ($LASTEXITCODE -eq 0) "chkdsk finds nothing wrong with the $($volume.FileSystem) partition, named $($volume.FileSystemLabel)"
    }
    $main | Add-PartitionAccessPath -AccessPath $stick
    if ($isMountedHere) { Mount-DiskImage -ImagePath $Iso -NoDriveLetter | Out-Null }
    $disc = (Get-DiskImage -ImagePath $Iso | Get-Volume).Path

    $made = Get-Tree "$stick\"
    $wanted = Get-Tree $disc
    $big = @($wanted.Keys | Where-Object { -not $isNtfs -and [IO.FileInfo]::new($wanted[$_]).Length -ge 4GB })
    $parts = @($made.Keys | Where-Object { $_ -like '*.swm' })
    $missing = @($wanted.Keys | Where-Object { $_ -notin $big -and -not $made.ContainsKey($_) })
    $extra = @($made.Keys | Where-Object { $_ -notin $parts -and -not $wanted.ContainsKey($_) })
    Assert-That ($missing.Count -eq 0 -and $extra.Count -eq 0) "all names are there, $($wanted.Count) in the ISO; missing: $($missing -join ', '); extra: $($extra -join ', ')"
    $pairs = $wanted.Keys | Where-Object { $_ -notin $big -and $made.ContainsKey($_) } | ForEach-Object { [pscustomobject]@{ Name = $_; Left = $wanted[$_]; Right = $made[$_] } }
    $different = @($pairs | ForEach-Object -ThrottleLimit 6 -Parallel {
        if ((Get-FileHash -LiteralPath $_.Left).Hash -ne (Get-FileHash -LiteralPath $_.Right).Hash) { $_.Name }
    })
    Assert-That ($different.Count -eq 0) "$(@($pairs).Count) files equal those in the ISO; different: $($different -join ', ')"

    if ($isNtfs) {
        $small | Add-PartitionAccessPath -AccessPath $starter
        $starters = Get-Tree "$starter\"
        $wrong = @($starters.Keys | Where-Object { -not $wanted.ContainsKey($_) -or (Get-FileHash -LiteralPath $starters[$_]).Hash -ne (Get-FileHash -LiteralPath $wanted[$_]).Hash })
        $needed = @('efi\boot\bootx64.efi', 'sources\boot.wim') + $(if (-not $isGpt) { 'bootmgr', 'boot\bcd' })
        $absent = @($needed | Where-Object { -not $starters.ContainsKey($_) })
        Assert-That ($wrong.Count -eq 0 -and $absent.Count -eq 0) "the FAT32 partition holds $($starters.Count) files of the ISO that start a computer; wrong: $wrong; absent: $absent"
    }

    foreach ($name in $big) {
        $first = Join-Path $stick ([IO.Path]::ChangeExtension($name, '.swm'))
        $editions = Get-Editions "$disc$name"
        Assert-That ($editions.Count -gt 0 -and ($editions -join "`n") -eq ((Get-Editions $first) -join "`n")) "DISM lists the same $($editions.Count / 3) editions in $name and in its $($parts.Count) parts"
        if ($Apply) {
            dism /English /Apply-Image "/ImageFile:$first" "/SWMFile:$($first -replace '\.swm$', '*.swm')" /Index:1 "/ApplyDir:$applied" /CheckIntegrity /Verify "/ScratchDir:$Folder" | Select-Object -Last 2 | Write-Host
            Assert-That ($LASTEXITCODE -eq 0 -and (Test-Path "$applied\Windows\System32\ntoskrnl.exe")) 'DISM unpacks the first edition from the parts'
        }
    }
} finally {
    foreach ($image in @($file) + $(if ($isMountedHere) { $Iso })) { Dismount-DiskImage -ImagePath $image -ErrorAction SilentlyContinue | Out-Null }
}
if (-not $Apply) { Remove-Item $Folder -Recurse -Force }
if ($failures.Count -gt 0) { Write-Host "$($failures.Count) failed"; exit 1 }
Write-Host 'The install stick is right'
