<#
.SYNOPSIS
Tests writing to whole disks on virtual disks that this script makes and removes. Needs PowerShell 7 in an administrator terminal.
#>
param([string]$Program = "$PSScriptRoot/../dist/windows/bloodetcher.com")
Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'
$Program = (Resolve-Path $Program).Path
$folder = Join-Path ([IO.Path]::GetTempPath()) "bloodetcher-disks-$PID"
$failures = [Collections.Generic.List[string]]::new()
$MiB = 1MB
$clock = [Diagnostics.Stopwatch]::StartNew()

function Assert-That([bool]$isTrue, [string]$what) {
    $time = '{0,5:n1}s' -f $clock.Elapsed.TotalSeconds
    if ($isTrue) { Write-Host "ok   $time  $what" } else { Write-Host "FAIL $time  $what"; $failures.Add($what) }
}

function New-TestDisk([string]$name, [int]$megabytes) {
    $file = Join-Path $folder "$name.vhdx"
    $script = Join-Path $folder 'create.txt'
    Set-Content $script "create vdisk file=`"$file`" maximum=$megabytes type=expandable"
    diskpart /s $script | Out-Null
    if ($LASTEXITCODE -ne 0) { throw "diskpart could not create $file" }
    Connect-TestDisk $file
}

function Assert-Own([int]$number, [string]$file) {
    $disk = Get-Disk -Number $number
    if ($disk.BusType -ne 'File Backed Virtual' -or $disk.Location -ne $file) { throw "Disk $number is not $file" }
}

function Connect-TestDisk([string]$file, [switch]$ReadOnly) {
    $access = if ($ReadOnly) { 'ReadOnly' } else { 'ReadWrite' }
    Mount-DiskImage -ImagePath $file -NoDriveLetter -Access $access | Out-Null
    $number = (Get-DiskImage -ImagePath $file).Number
    Assert-Own $number $file
    [pscustomobject]@{ File = $file; Number = $number; Path = "\\.\PhysicalDrive$number"; Size = (Get-Disk -Number $number).Size }
}

function Add-TestVolume($disk, [string]$kind = 'NTFS') {
    Assert-Own $disk.Number $disk.File
    Initialize-Disk -Number $disk.Number -PartitionStyle GPT
    $partition = New-Partition -DiskNumber $disk.Number -UseMaximumSize
    $partition | Format-Volume -FileSystem $kind -NewFileSystemLabel 'BLOODTEST' | Out-Null
    $mount = Join-Path $folder "mount$($disk.Number)"
    New-Item -ItemType Directory $mount | Out-Null
    $partition | Add-PartitionAccessPath -AccessPath $mount
    $mount
}

function Add-GuardedVolume($disk) {
    $null = Add-TestVolume $disk
    Get-Partition -DiskNumber $disk.Number | Where-Object Size -GT 20MB | Set-Partition -IsReadOnly $true
}

function Read-Disk($disk, [int]$count) {
    $handle = [IO.File]::OpenHandle($disk.Path, 'Open', 'Read', 'ReadWrite')
    $stream = [IO.FileStream]::new($handle, 'Read', 0)
    try {
        $bytes = [byte[]]::new([Math]::Ceiling($count / 4096) * 4096)
        $stream.ReadExactly($bytes, 0, $bytes.Length)
        , [byte[]][ArraySegment[byte]]::new($bytes, 0, $count).ToArray()
    } finally { $stream.Dispose() }
}

function Get-Digest([byte[]]$bytes) { [Convert]::ToHexString([Security.Cryptography.SHA256]::HashData($bytes)) }

function Get-SettledDigest($disk) {
    $known = ''
    $since = [Diagnostics.Stopwatch]::StartNew()
    while ($since.Elapsed.TotalSeconds -lt 4) {
        $digest = Get-Digest (Read-Disk $disk $disk.Size)
        if ($digest -ne $known) { $since.Restart() }
        $known = $digest
        Start-Sleep -Milliseconds 500
    }
    $known
}

function Invoke-Write([string]$image, $disks) {
    foreach ($disk in $disks) { Assert-Own $disk.Number $disk.File }
    $words = @($image) + @($disks | ForEach-Object { '--to', $_.Path }) + @('--allow-unusual', '--no-eject', '--json')
    $asked = & $Program write @words | Select-Object -Last 1 | ConvertFrom-Json
    if ($asked.error.code -ne 'plan_needed') { return [pscustomobject]@{ Exit = 99; Last = $asked } }
    $lines = @(& $Program write @words --plan $asked.plan.id)
    [pscustomobject]@{ Exit = $LASTEXITCODE; Last = $lines[-1] | ConvertFrom-Json }
}

function Start-Writer([string]$image, $disk, [long]$speed) {
    Assert-Own $disk.Number $disk.File
    $listed = (& $Program drives --all --json | ConvertFrom-Json).drives | Where-Object path -EQ $disk.Path
    $job = @{
        image = $image; verify = $true; eject = $false; practice_dir = ''; max_bytes_per_second = $speed
        targets = @(@{ path = $disk.Path; serial = $listed.serial; size = $disk.Size })
    } | ConvertTo-Json -Compress -Depth 4
    $start = [Diagnostics.ProcessStartInfo]::new($Program, '--writer')
    $start.RedirectStandardInput = $start.RedirectStandardOutput = $true
    $writer = [Diagnostics.Process]::Start($start)
    $writer.StandardInput.WriteLine($job)
    $writer.StandardInput.Flush()
    $heard = ''
    do { $line = $writer.StandardOutput.ReadLine(); $heard += "$line`n" } while ($null -ne $line -and $line -notmatch '"bytes":[1-9]')
    if ($null -eq $line) { Write-Host $heard }
    $writer
}

function Invoke-Task([string[]]$words) {
    $sure = if ($words[0] -eq 'save') { @() } else { @('--allow-unusual') }
    $all = $words + $sure + @('--no-eject', '--json')
    $asked = & $Program @all | Select-Object -Last 1 | ConvertFrom-Json
    if ($asked.error.code -ne 'plan_needed') { return [pscustomobject]@{ Exit = 99; Last = $asked; Said = '' } }
    $lines = @(& $Program @all --plan $asked.plan.id)
    [pscustomobject]@{ Exit = $LASTEXITCODE; Last = $lines[-1] | ConvertFrom-Json; Said = $lines -join "`n" }
}

function Get-Problem($result) {
    Set-StrictMode -Off
    "exit $($result.Exit) $($result.Last.error.message) $($result.Last.drives.message)"
}

function Test-Format($disk, [string]$kind, [string[]]$options, [string]$label) {
    Assert-Own $disk.Number $disk.File
    $result = Invoke-Task (@('format', '--to', $disk.Path, '--file-system', $kind, '--name', $label) + $options)
    Update-Disk -Number $disk.Number
    $partition = Get-Partition -DiskNumber $disk.Number | Where-Object Size -GT 4MB
    $volume = $partition | Get-Volume
    $isMade = $result.Exit -eq 0 -and $volume.FileSystem -eq $kind -and $volume.FileSystemLabel -eq $label
    Assert-That $isMade "Windows sees $kind called $label ($options): $($volume.FileSystem), $($volume.FileSystemLabel), $(Get-Problem $result)"
    if (-not $isMade) { return }
    $report = chkdsk $volume.Path.TrimEnd('\') | Out-String
    Assert-That ($LASTEXITCODE -eq 0) "Windows finds no errors on $kind"
    if ($LASTEXITCODE -ne 0) { Write-Host $report }
    $mount = Join-Path $folder "format-$([Guid]::NewGuid())"
    New-Item -ItemType Directory $mount | Out-Null
    $partition | Add-PartitionAccessPath -AccessPath $mount
    $bytes = [byte[]]::new(3MB)
    [Random]::new(9).NextBytes($bytes)
    [IO.File]::WriteAllBytes("$mount\kept.bin", $bytes)
    Assert-That ((Get-Digest ([IO.File]::ReadAllBytes("$mount\kept.bin"))) -eq (Get-Digest $bytes)) "$kind keeps a file"
    $partition | Remove-PartitionAccessPath -AccessPath $mount
}

function Get-Text([byte[]]$bytes, [int]$at, [int]$count) { [Text.Encoding]::UTF8.GetString($bytes, $at, $count).TrimEnd([char]0) }

function Test-Linux($disk, [long]$at, [string]$label, [string]$what) {
    Update-Disk -Number $disk.Number
    $partition = Get-Partition -DiskNumber $disk.Number | Where-Object Offset -EQ $at
    if ((Get-Disk -Number $disk.Number).PartitionStyle -eq 'GPT') {
        Assert-That ("$($partition.GptType)" -eq '{0fc63daf-8483-4772-8e79-3d69d8477de4}') "$what is a Linux partition: $($partition.GptType)"
        Assert-That (-not [int]$partition.DriveLetter) "Windows gives $what no letter, so it does not ask to format it"
    } else {
        Assert-That ($partition.MbrType -eq 0x83) "$what is a Linux partition: $($partition.MbrType)"
    }
    $bytes = Read-Disk $disk ($at + 4096)
    Assert-That ([BitConverter]::ToUInt16($bytes, $at + 1080) -eq 0xef53 -and (Get-Text $bytes ($at + 1144) 16) -eq $label) "$what holds ext4 called $label"
}

function Start-Save([string]$file, $disk, [int]$caller) {
    Assert-Own $disk.Number $disk.File
    $listed = (& $Program drives --all --json | ConvertFrom-Json).drives | Where-Object path -EQ $disk.Path
    $job = @{
        task = 'Save'; image = $file; verify = $true; eject = $false; practice_dir = ''; max_bytes_per_second = 0
        targets = @(@{ path = $disk.Path; serial = $listed.serial; size = $disk.Size })
    } | ConvertTo-Json -Compress -Depth 4
    $start = [Diagnostics.ProcessStartInfo]::new($Program, '--writer')
    $start.RedirectStandardInput = $start.RedirectStandardOutput = $true
    $start.Environment['BLOODETCHER_CALLER'] = $caller
    $writer = [Diagnostics.Process]::Start($start)
    $writer.StandardInput.WriteLine($job)
    $writer.StandardInput.Flush()
    $heard = [Collections.Generic.List[string]]::new()
    do { $line = $writer.StandardOutput.ReadLine(); if ($line) { $heard.Add($line) } } while ($line -and $line -notmatch '^\{"Finished"')
    $writer.StandardInput.Close()
    $writer.WaitForExit()
    $heard -join "`n"
}

function Start-Work($job) {
    $start = [Diagnostics.ProcessStartInfo]::new($Program, '--writer')
    $start.RedirectStandardInput = $start.RedirectStandardOutput = $true
    $start.Environment['BLOODETCHER_CALLER'] = (Get-Process explorer | Select-Object -First 1).Id
    $worker = [Diagnostics.Process]::Start($start)
    $worker.StandardInput.WriteLine(($job | ConvertTo-Json -Compress -Depth 5))
    $worker.StandardInput.Flush()
    $worker
}

function Start-Format($target, [bool]$isUndo) {
    $start = [Diagnostics.ProcessStartInfo]::new($Program)
    $start.ArgumentList.Add('--format-disk')
    $start.ArgumentList.Add((@{ target = $target; is_ntfs = $true; cluster = 0; label = 'WRONG'; autorun = @(1); is_undo = $isUndo } | ConvertTo-Json -Compress))
    [Diagnostics.Process]::Start($start)
}

function Get-Target($disk) {
    $facts = (& $Program --list-disks | ConvertFrom-Json).disks | Where-Object number -EQ $disk.Number
    @{ path = $disk.Path; serial = $facts.serial.Trim(); size = $facts.size; sequence = $facts.arrival + $facts.media_changes }
}

function Test-Swap([string]$moment, [string]$cue, $wishes, [string]$spare, [string]$digest, $companion) {
    $leaving = New-TestDisk "swap-$([Guid]::NewGuid())" 64
    $job = @{ image = $image; verify = $true; eject = $false; practice_dir = ''; max_bytes_per_second = 40 * $MiB; targets = @(Get-Target $leaving) }
    foreach ($wish in $wishes.Keys) { $job[$wish] = $wishes[$wish] }
    if ($companion) { $job.targets += Get-Target $companion }
    $worker = Start-Work $job
    do { $line = $worker.StandardOutput.ReadLine() } while ($null -ne $line -and $line -notmatch $cue)
    if ($job['task'] -eq 'Format') { Start-Sleep -Milliseconds 300 }
    $isWorking = $null -ne $line
    Dismount-DiskImage -ImagePath $leaving.File | Out-Null
    $coming = Connect-TestDisk $spare
    $said = $worker.StandardOutput.ReadToEnd()
    $worker.WaitForExit()
    $isUntouched = (Get-Digest (Read-Disk $coming $coming.Size)) -eq $digest
    Dismount-DiskImage -ImagePath $spare | Out-Null
    $told = if ($said -match '"target":0,"message":"([^"]*)"') { $Matches[1] } else { $said }
    Assert-That ($isWorking -and $isUntouched -and $told -match 'was swapped' -and -not (Test-Path (Join-Path $folder 'swapped.img'))) "a disk swapped $moment is noticed and the new one is left alone: disk $($leaving.Number), then $($coming.Number), $told"
}

New-Item -ItemType Directory $folder | Out-Null
try {
    $bytes = [byte[]]::new(40 * $MiB + 700)
    [Random]::new(5).NextBytes($bytes)
    $image = Join-Path $folder 'os.img'
    $little = Join-Path $folder 'little.img'
    [IO.File]::WriteAllBytes($image, $bytes)
    [IO.File]::WriteAllBytes($little, $bytes[0..999])

    $first = New-TestDisk 'first' 96
    $second = New-TestDisk 'second' 128
    $mount = Add-TestVolume $first
    $null = Add-TestVolume $second
    $old = Join-Path $mount 'old.txt'
    Set-Content $old 'old'

    $listed = (& $Program drives --all --json | ConvertFrom-Json).drives | Where-Object path -EQ $first.Path
    $named = (& $Program --list-disks | ConvertFrom-Json).disks
    Assert-That (($named | Where-Object number -EQ $first.Number).volumes -contains 'BLOODTEST' -and @($named.volumes) -match "\($($env:SystemDrive)\)$") "file systems are listed by name and letter"
    Assert-That ($listed.needs_allow_unusual -and $listed.writable -and $listed.mounts.Count -ge 1) 'a virtual disk needs an extra yes and shows its mount'
    & $Program write $image --to $first.Path --plan x --json | Out-Null
    Assert-That ($LASTEXITCODE -ne 0 -and (Test-Path $old)) 'nothing is written without the extra yes'

    $busy = [IO.File]::Open($old, 'Open', 'Read', 'None')
    try { $result = Invoke-Write $image @($first, $second) } finally { $busy.Dispose() }
    $outcomes = @($result.Last.drives | ForEach-Object outcome) -join ', '
    Assert-That ($outcomes -eq 'failed, done') "a volume in use fails alone ($outcomes): $($result.Last.drives[0].message)"
    Assert-That (Test-Path $old) 'the drive in use keeps its files'

    $result = Invoke-Write $image @($first, $second)
    Assert-That ($result.Exit -eq 0) "two disks are written at once, one of them mounted: exit $($result.Exit)"
    foreach ($disk in $first, $second) { Assert-That ((Get-Digest (Read-Disk $disk $bytes.Length)) -eq (Get-Digest $bytes)) "disk $($disk.Number) holds the image" }

    $words = @('write', $image, '--to', $first.Path, '--allow-unusual', '--json')
    $stale = (& $Program @words | Select-Object -Last 1 | ConvertFrom-Json).plan.id
    Dismount-DiskImage -ImagePath $first.File | Out-Null
    $first = Connect-TestDisk $first.File
    $words[3] = $first.Path
    $answer = & $Program @words --plan $stale | Select-Object -Last 1 | ConvertFrom-Json
    Assert-That (-not $answer.ok -and $answer.error.code -eq 'plan_changed') "a disk that was plugged in again needs a new plan: $($answer.error.code)"

    foreach ($how in 'cancelling', 'a lost connection') {
        $writer = Start-Writer $image $first (4 * $MiB)
        $waited = [Diagnostics.Stopwatch]::StartNew()
        if ($how -eq 'cancelling') { $writer.StandardInput.WriteLine('cancel'); $writer.StandardInput.Flush() } else { $writer.StandardInput.Close() }
        $rest = $writer.StandardOutput.ReadToEnd()
        $isOver = $writer.WaitForExit(5000)
        Assert-That ($isOver -and $rest -match '"cancelled":true' -and $waited.ElapsedMilliseconds -lt 3000) "$how stops the writer after $($waited.ElapsedMilliseconds) ms"
        if (-not $isOver) { $writer.Kill() }
        $whole = Read-Disk $first $first.Size
        $ends = [byte[]]$whole[0..($MiB - 1)] + [byte[]]$whole[($whole.Length - $MiB)..($whole.Length - 1)]
        Assert-That ((Get-Digest $ends) -eq (Get-Digest ([byte[]]::new(2 * $MiB)))) "$how blanks both ends of the disk"
    }

    $writer = Start-Writer $image $first (8 * $MiB)
    $attempts = @{
        'change' = { [IO.File]::Open($image, 'Open', 'Write', 'ReadWrite, Delete').Dispose() }
        'rename' = { [IO.File]::Move($image, "$image.moved") }
        'delete' = { [IO.File]::Delete($image) }
    }
    foreach ($what in $attempts.Keys) {
        $isRefused = $false
        try { & $attempts[$what] } catch { $isRefused = $true }
        Assert-That ($isRefused -and -not $writer.HasExited) "nobody can $what the image while it is written"
    }
    $writer.StandardInput.Close()
    $writer.WaitForExit()

    $tiny = New-TestDisk 'tiny' 16
    $result = Invoke-Write $image @($tiny)
    Assert-That ($result.Exit -ne 0) "a disk that is too small is refused: $($result.Last.error.code)"
    Dismount-DiskImage -ImagePath $tiny.File | Out-Null
    $tiny = Connect-TestDisk $tiny.File -ReadOnly
    $result = Invoke-Write $little @($tiny)
    Assert-That ($result.Exit -ne 0) "a write-protected disk is refused: $($result.Last.error.code)"
    Dismount-DiskImage -ImagePath $tiny.File | Out-Null
    $tiny = Connect-TestDisk $tiny.File
    $result = Invoke-Write $little @($tiny)
    $head = Read-Disk $tiny 4096
    $padding = @($head[1000..1023] | Where-Object { $_ -ne 0 }).Count
    Assert-That ($result.Exit -eq 0 -and (Get-Digest $head[0..999]) -eq (Get-Digest $bytes[0..999]) -and $padding -eq 0) 'an image that ends inside a sector is filled up with zeros'

    $blank = New-TestDisk 'blank' 600
    Test-Format $blank 'FAT32' @() 'BONES'
    Test-Format $blank 'exFAT' @('--table', 'gpt') 'Bones'
    Test-Format $blank 'NTFS' @('--cluster-size', '8K') 'Größe 骨 stick'
    Test-Format $blank 'NTFS' @('--table', 'gpt', '--full-format', '--test', '1') 'Tested'
    Test-Format $blank 'UDF' @() 'Bones'
    foreach ($options in @('--table', 'mbr'), @('--cluster-size', '1K', '--full-format')) {
        $result = Invoke-Task (@('format', '--to', $blank.Path, '--file-system', 'ext4', '--name', 'Größe') + $options)
        Assert-That ($result.Exit -eq 0) "a disk is formatted as ext4 ($options): $(Get-Problem $result)"
        Test-Linux $blank 1MB 'Größe' "the ext4 disk ($options)"
    }
    $before = Get-Digest (Read-Disk $blank 4MB)
    $result = Invoke-Task @('format', '--to', $blank.Path, '--file-system', 'refs')
    Assert-That ($result.Exit -ne 0 -and (Get-Digest (Read-Disk $blank 4MB)) -eq $before) "refs is refused and the disk stays as it was: $($result.Last.error.message)"

    $live = Join-Path $folder 'live.iso'
    python "$PSScriptRoot/live_disc.py" $live
    if ($LASTEXITCODE -ne 0) { throw 'the live image could not be made' }
    $before = Get-Digest (Read-Disk $blank 4MB)
    $result = Invoke-Task @('write', $live, '--to', $blank.Path, '--keep-files', '2GB')
    Assert-That ($result.Exit -ne 0 -and (Get-Digest (Read-Disk $blank 4MB)) -eq $before) "more room than the disk has is refused: $(Get-Problem $result)"
    Test-Format $blank 'exFAT' @() 'After ext4'
    foreach ($round in 'a live stick with room to keep files', 'the same stick again') {
        $result = Invoke-Task @('write', $live, '--to', $blank.Path, '--keep-files', '300MB')
        Assert-That ($result.Exit -eq 0) "$round is written: $(Get-Problem $result)"
        if ($result.Exit -ne 0) { continue }
        Test-Linux $blank 2MB 'persistence' "the room on $round"
        $menu = Get-Text (Read-Disk $blank 1MB) (31 * 2048) 2048
        Assert-That ($menu -eq "linux /live/vmlinuz boot=live persistence quiet`n") "the start menu of $round turns the room on"
    }
    Test-Format $blank 'exFAT' @() 'After live'
    $result = Invoke-Task @('write', $image, '--to', $first.Path, '--test', '2')
    Assert-That ($result.Exit -eq 0 -and $result.Said -match '"stage":"testing"') "a disk is tested twice and then written: $(Get-Problem $result)"
    Assert-That ((Get-Digest (Read-Disk $first $bytes.Length)) -eq (Get-Digest $bytes)) 'the tested disk holds the image'

    $whole = Get-Digest (Read-Disk $first $first.Size)
    $raw = Join-Path $folder 'copy.img'
    $result = Invoke-Task @('save', $raw, '--from', $first.Path)
    Assert-That ($result.Exit -eq 0 -and (Get-FileHash $raw).Hash -eq $whole) "a disk is saved byte for byte: $(Get-Problem $result)"
    Assert-That (-not ((Get-Item $raw -Force).Attributes -band 'Hidden')) 'the new file is not hidden'
    $result = Invoke-Task @('save', $raw, '--from', $first.Path)
    Assert-That ($result.Last.error.code -eq 'file_refused' -and (Get-FileHash $raw).Hash -eq $whole) "a file that is there is kept: $($result.Last.error.message)"
    foreach ($ending in 'gz', 'xz', 'zst') {
        $packed = Join-Path $folder "copy.img.$ending"
        $result = Invoke-Task @('save', $packed, '--from', $first.Path)
        $back = Invoke-Write $packed @($second)
        Assert-That ($result.Exit -eq 0 -and $back.Exit -eq 0 -and (Get-Digest (Read-Disk $second $first.Size)) -eq $whole) "a disk saved as $ending comes back the same: $(Get-Problem $result)"
    }
    $virtual = Join-Path $folder 'copy.vhd'
    $result = Invoke-Task @('save', $virtual, '--from', $first.Path)
    $opened = Mount-DiskImage -ImagePath $virtual -NoDriveLetter -Access ReadOnly -PassThru -ErrorAction SilentlyContinue | Get-DiskImage
    $isSame = $opened -and (Get-Digest (Read-Disk ([pscustomobject]@{ Path = "\\.\PhysicalDrive$($opened.Number)" }) $first.Size)) -eq $whole
    Assert-That ($result.Exit -eq 0 -and $isSame) "Windows opens the disk saved as VHD: $(Get-Problem $result)"
    Dismount-DiskImage -ImagePath $virtual -ErrorAction SilentlyContinue | Out-Null

    $explorer = (Get-Process explorer | Select-Object -First 1).Id
    $own = Join-Path $folder 'own.img'
    $said = Start-Save $own $first $explorer
    Assert-That ($said -match '"succeeded":1' -and (Get-FileHash $own).Hash -eq $whole) "a disk is saved with the rights of the program that asked: $(($said -split "`n")[-1])"
    $foreign = Join-Path $env:windir 'bloodetcher-test.img'
    $said = Start-Save $foreign $first $explorer
    Assert-That ($said -match 'cannot save in this folder' -and -not (Test-Path $foreign)) "nothing is saved where only administrators may write: $(($said -split "`n")[-2])"
    Assert-That (@(Get-ChildItem $folder -Force -Filter '.bloodetcher-*').Count -eq 0) 'no unfinished file is left'

    $bare = New-TestDisk 'bare' 64
    $result = Invoke-Task @('format', '--to', $bare.Path, '--file-system', 'ntfs', '--name', 'First')
    $volume = Get-Partition -DiskNumber $bare.Number -ErrorAction SilentlyContinue | Get-Volume
    Assert-That ($result.Exit -eq 0 -and "$($volume.FileSystem) $($volume.FileSystemLabel)" -eq 'NTFS First') "a disk that never had a partition becomes NTFS: $(Get-Problem $result)"

    Dismount-DiskImage -ImagePath $bare.File | Out-Null
    $bare = Connect-TestDisk $bare.File -ReadOnly
    $copy = Join-Path $folder 'protected.img'
    $result = Invoke-Task @('save', $copy, '--from', $bare.Path)
    Assert-That ($result.Exit -eq 0 -and (Get-FileHash $copy).Hash -eq (Get-Digest (Read-Disk $bare $bare.Size))) "a write-protected disk is saved: $(Get-Problem $result)"
    Dismount-DiskImage -ImagePath $bare.File | Out-Null

    $coming = New-TestDisk 'coming' 64
    Set-Content (Join-Path (Add-TestVolume $coming 'FAT32') 'precious.txt') 'precious'
    Dismount-DiskImage -ImagePath $coming.File | Out-Null
    $coming = Connect-TestDisk $coming.File
    $before = Get-SettledDigest $coming
    foreach ($isUndo in $false, $true) {
        foreach ($count in 'one more', 'unknown') {
            $target = Get-Target $coming
            $target.sequence = if ($count -eq 'unknown') { 0 } else { $target.sequence + 1 }
            $formatter = Start-Format $target $isUndo
            $isOver = $formatter.WaitForExit(45000)
            $isSame = (Get-Digest (Read-Disk $coming $coming.Size)) -eq $before
            Assert-That ($isOver -and $formatter.ExitCode -ne 0 -and $isSame) "nothing is $(if ($isUndo) { 'blanked' } else { 'formatted' }) when the count of the disk is $count"
        }
    }
    Dismount-DiskImage -ImagePath $coming.File | Out-Null
    $leaving = New-TestDisk 'leaving' 64
    $formatter = Start-Format (Get-Target $leaving) $false
    Start-Sleep 2
    $isWaiting = -not $formatter.HasExited
    Dismount-DiskImage -ImagePath $leaving.File | Out-Null
    $coming = Connect-TestDisk $coming.File
    $isOver = $formatter.WaitForExit(45000)
    $isSame = (Get-Digest (Read-Disk $coming $coming.Size)) -eq $before
    Assert-That ($isWaiting -and $isOver -and $formatter.ExitCode -ne 0 -and $isSame) "a disk that takes the place of the one to format stays byte for byte the same: disk $($leaving.Number), then $($coming.Number)"

    $spare = New-TestDisk 'spare' 64
    $noise = [byte[]]::new($spare.Size)
    [Random]::new(8).NextBytes($noise)
    $handle = [IO.File]::OpenHandle($spare.Path, 'Open', 'ReadWrite', 'ReadWrite')
    [IO.RandomAccess]::Write($handle, $noise, 0)
    $handle.Dispose()
    $digest = Get-Digest $noise
    Dismount-DiskImage -ImagePath $spare.File | Out-Null
    $begun = '"stage":"{0}","bytes":\d{{7}}'
    Test-Swap 'during the drive test' ($begun -f 'Testing') @{ surface_passes = 1 } $spare.File $digest
    Test-Swap 'while it waits for a slower one' '"target":0,"stage":"Testing","bytes":(\d+),"total":\1,' @{ surface_passes = 1 } $spare.File $digest $second
    Test-Swap 'while it is written' ($begun -f 'Writing') @{} $spare.File $digest
    Test-Swap 'while it is checked' ($begun -f 'Verifying') @{} $spare.File $digest
    Test-Swap 'while Windows formats it' '"stage":"Flushing"' @{ task = 'Format'; image = ''; layout = @{ file_system = 'Ntfs' } } $spare.File $digest
    Test-Swap 'while it is saved' ($begun -f 'Writing') @{ task = 'Save'; image = (Join-Path $folder 'swapped.img') } $spare.File $digest

    $bystander = New-TestDisk 'bystander' 64
    Add-GuardedVolume $bystander
    $untouched = Get-SettledDigest $bystander
    $guarded = New-TestDisk 'guarded' 128
    foreach ($task in 'write', 'format') {
        Add-GuardedVolume $guarded
        $result = if ($task -eq 'write') { Invoke-Write $image @($guarded) } else { Invoke-Task @('format', '--to', $guarded.Path, '--file-system', 'ext4') }
        Assert-That ($result.Exit -eq 0) "$task replaces a read-only partition, as on an Ubuntu stick: $(Get-Problem $result)"
        Assert-Own $guarded.Number $guarded.File
        Clear-Disk -Number $guarded.Number -RemoveData -Confirm:$false -ErrorAction SilentlyContinue
        Remove-Item (Join-Path $folder "mount$($guarded.Number)")
    }
    Assert-That ((Get-Digest (Read-Disk $bystander $bystander.Size)) -eq $untouched) 'another disk with a read-only partition keeps every byte'

    Dismount-DiskImage -ImagePath $bystander.File | Out-Null
    $bystander = Connect-TestDisk $bystander.File -ReadOnly
    $untouched = Get-SettledDigest $bystander
    foreach ($wishes in @{ image = $image }, @{ image = ''; task = 'Format'; layout = @{ file_system = 'Ext4' } }) {
        $worker = Start-Work ($wishes + @{ verify = $true; eject = $false; practice_dir = ''; max_bytes_per_second = 0; targets = @(Get-Target $bystander) })
        $said = $worker.StandardOutput.ReadToEnd()
        $worker.WaitForExit()
        $isSame = (Get-Digest (Read-Disk $bystander $bystander.Size)) -eq $untouched
        Assert-That ($said -match 'This drive is write-protected' -and $said -match '"succeeded":0' -and $isSame) "the writer itself refuses a write-protected disk with a read-only partition: $(($said -split "`n")[0])"
    }

    $limited = New-TestDisk 'limited' 512
    $mount = Add-TestVolume $limited
    $said = Start-Save (Join-Path $mount 'mounted.img') $first $explorer
    Assert-That ($said -match '"succeeded":1' -and (Get-FileHash "$mount\mounted.img").Hash -eq $whole) "a disk is saved into a folder where another disk is mounted: $(($said -split "`n")[-1])"
    Remove-Item "$mount\mounted.img"
    fsutil quota enforce $mount | Out-Null
    fsutil quota modify $mount (10 * $MiB) (20 * $MiB) ([Security.Principal.WindowsIdentity]::GetCurrent().Name) | Out-Null
    $said = Start-Save (Join-Path $mount 'big.img') $first $explorer
    Assert-That ($said -match 'but the disk with this folder has 2\d MB free' -and @(Get-ChildItem $mount -Force -Filter '*bloodetcher*').Count -eq 0 -and -not (Test-Path "$mount\big.img")) "saving respects the disk quota of the user: $(($said -split "`n")[-2])"
} finally {
    Get-ChildItem $folder -Include *.vhdx, *.vhd -Recurse -Depth 0 | ForEach-Object { Dismount-DiskImage -ImagePath $_.FullName -ErrorAction SilentlyContinue | Out-Null }
    Remove-Item $folder -Recurse -Force
}
if ($failures.Count -gt 0) { Write-Host "$($failures.Count) failed"; exit 1 }
Write-Host 'All disk tests passed'
