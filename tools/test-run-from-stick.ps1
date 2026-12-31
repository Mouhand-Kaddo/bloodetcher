<#
.SYNOPSIS
Makes a stick that Windows runs from on a virtual disk, from a real ISO, and checks it with Microsoft's own tools. Needs PowerShell 7 in an administrator terminal and about 25 GB of free space.
.DESCRIPTION
No computer starts from the stick here. An ISO of an older Windows is imitated by changing the build number in a copy.
.PARAMETER Options
More choices for the stick, such as --edition, 1.
.PARAMETER Apply
Also unpacks the first edition onto the stick with DISM, as its first start does, which needs about 20 GB more and several minutes.
#>
param(
    [Parameter(Mandatory)][string]$Iso,
    [string]$Program = "$PSScriptRoot/../dist/windows/bloodetcher.com",
    [string]$Folder = (Join-Path ([IO.Path]::GetTempPath()) "bloodetcher-portable-$PID"),
    [int]$Megabytes = 65536,
    [string[]]$Options = @(),
    [switch]$Apply
)
Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'
$Program = (Resolve-Path $Program).Path
$Iso = (Resolve-Path $Iso).Path
$isMountedHere = -not (Get-DiskImage -ImagePath $Iso).Attached
$failures = [Collections.Generic.List[string]]::new()
$clock = [Diagnostics.Stopwatch]::StartNew()

function Assert-That([bool]$isTrue, [string]$what) {
    $time = '{0,6:n1}s' -f $clock.Elapsed.TotalSeconds
    if ($isTrue) { Write-Host "ok   $time  $what" } else { Write-Host "FAIL $time  $what"; $failures.Add($what) }
}

Add-Type -Namespace Own -Name Rights -MemberDefinition '[DllImport("ntdll.dll")] public static extern uint RtlAdjustPrivilege(uint right, bool isOn, bool isForThread, out bool wasOn);'

function Remove-WindowsFiles([string]$folder) {
    $listAnyFolder = 17
    $deleteAnyFile = 18
    $wasOn = $false
    foreach ($right in $listAnyFolder, $deleteAnyFile) {
        if ([Own.Rights]::RtlAdjustPrivilege($right, $true, $false, [ref]$wasOn) -ne 0) { throw "Files of Windows are left in $folder" }
    }
    Remove-Item $folder -Recurse -Force
}

function Connect-Own([string]$file) {
    Mount-DiskImage -ImagePath $file -NoDriveLetter | Out-Null
    $disk = Get-Disk -Number (Get-DiskImage -ImagePath $file).Number
    if ($disk.BusType -ne 'File Backed Virtual' -or $disk.Location -ne $file) { throw "Disk $($disk.Number) is not $file" }
    $disk
}

function New-UsedDisk([string]$name, [int]$size) {
    $file = Join-Path $Folder "$name.vhdx"
    $script = Join-Path $Folder 'create.txt'
    Set-Content $script "create vdisk file=`"$file`" maximum=$size type=expandable"
    diskpart /s $script | Out-Null
    $disk = Connect-Own $file
    Initialize-Disk -Number $disk.Number -PartitionStyle GPT
    $partition = New-Partition -DiskNumber $disk.Number -UseMaximumSize
    $partition | Format-Volume -FileSystem exFAT -NewFileSystemLabel 'PRECIOUS' | Out-Null
    Dismount-DiskImage -ImagePath $file | Out-Null
    Connect-Own $file
}

function Get-StartDigest($disk) {
    $handle = [IO.File]::OpenHandle("\\.\PhysicalDrive$($disk.Number)", 'Open', 'Read', 'ReadWrite')
    try {
        $bytes = [byte[]]::new(64MB)
        $null = [IO.RandomAccess]::Read($handle, $bytes, 0)
        [Convert]::ToHexString([Security.Cryptography.SHA256]::HashData($bytes))
    } finally { $handle.Dispose() }
}

function Get-Words([string]$image, $disk) {
    @('write', $image, '--to', "\\.\PhysicalDrive$($disk.Number)", '--run-from-stick', '--allow-unusual', '--no-eject', '--json') + $Options
}

function Test-Refusal([string]$image, $disk, [string]$wanted, [string]$what) {
    $before = Get-StartDigest $disk
    $words = Get-Words $image $disk
    $said = & $Program @words | Select-Object -Last 1
    Assert-That ($LASTEXITCODE -ne 0 -and $said -match $wanted) "$what is refused before there is a plan: $said"
    $listed = (& $Program --list-disks | ConvertFrom-Json).disks | Where-Object number -EQ $disk.Number
    $job = @{
        image = $image; verify = $true; eject = $false; practice_dir = ''; max_bytes_per_second = 0; layout = @{ windows_use = 'Portable' }
        targets = @(@{ path = "\\.\PhysicalDrive$($disk.Number)"; serial = $listed.serial.Trim(); size = $listed.size; sequence = $listed.arrival + $listed.media_changes })
    } | ConvertTo-Json -Compress -Depth 4
    $start = [Diagnostics.ProcessStartInfo]::new($Program, '--writer')
    $start.RedirectStandardInput = $start.RedirectStandardOutput = $true
    $writer = [Diagnostics.Process]::Start($start)
    $writer.StandardInput.WriteLine($job)
    $writer.StandardInput.Flush()
    $heard = $writer.StandardOutput.ReadToEnd().Trim()
    $writer.WaitForExit()
    Assert-That ($writer.ExitCode -ne 0 -and $heard -match $wanted) "$what is refused by the writer itself: $heard"
    Assert-That ((Get-StartDigest $disk) -eq $before) "$what leaves the disk as it was"
}

Add-Type -TypeDefinition @'
using System; using System.IO; using System.Text;
public static class OldWindows {
    public static int Imitate(string iso) {
        byte[] mark = Encoding.Unicode.GetBytes("<BUILD>"), old = Encoding.Unicode.GetBytes("22631");
        int changed = 0, kept = mark.Length + old.Length;
        using var file = new FileStream(iso, FileMode.Open, FileAccess.ReadWrite);
        var bytes = new byte[16 << 20];
        long at = 0;
        while (at < file.Length) {
            file.Position = at;
            int len = file.ReadAtLeast(bytes, bytes.Length, false), from = 0;
            while (true) {
                int found = bytes.AsSpan(from, len - from).IndexOf(mark);
                if (found < 0 || from + found + kept > len) break;
                file.Position = at + from + found + mark.Length;
                file.Write(old);
                changed++;
                from += found + kept;
            }
            at += len < bytes.Length ? len : len - kept;
        }
        return changed;
    }
}
'@

function Get-Tree([string]$top) {
    $files = @{}
    $every = [IO.EnumerationOptions]@{ RecurseSubdirectories = $true; IgnoreInaccessible = $true; AttributesToSkip = 0 }
    foreach ($path in [IO.Directory]::EnumerateFiles($top, '*', $every)) { if ($path -notlike "${top}System Volume Information\*") { $files[$path.Substring($top.Length)] = $path } }
    $files
}

function Compare-Tree($made, $wanted) {
    $pairs = $wanted.Keys | Where-Object { $made.ContainsKey($_) } | ForEach-Object { [pscustomobject]@{ Name = $_; Left = $wanted[$_]; Right = $made[$_] } }
    [pscustomobject]@{
        Extra = @($made.Keys | Where-Object { -not $wanted.ContainsKey($_) } | Sort-Object)
        Missing = @($wanted.Keys | Where-Object { -not $made.ContainsKey($_) } | Sort-Object)
        Different = @($pairs | ForEach-Object -ThrottleLimit 6 -Parallel {
            if ((Get-FileHash -LiteralPath $_.Left).Hash -ne (Get-FileHash -LiteralPath $_.Right).Hash) { $_.Name }
        } | Sort-Object)
        Same = @($pairs).Count
    }
}

function Expand-Start([string]$image, [string]$name) {
    $to = Join-Path $Folder $name
    New-Item -ItemType Directory $to | Out-Null
    $said = dism /English /Apply-Image "/ImageFile:$image" /Index:2 "/ApplyDir:$to" /Verify "/ScratchDir:$Folder"
    Assert-That ($LASTEXITCODE -eq 0) "DISM unpacks the Windows that starts first, $name`: $($said | Select-Object -Last 1)"
    $to
}

function Read-Hive([string]$file, [string]$path, [string]$name) {
    $copy = Join-Path $Folder "hive-$([Guid]::NewGuid())"
    Copy-Item -LiteralPath $file $copy
    reg load HKLM\bloodetcher-test $copy | Out-Null
    if ($LASTEXITCODE -ne 0) { return 'does not load' }
    try { (reg query "HKLM\bloodetcher-test\$path" /v $name | Select-String 'REG_DWORD\s+(\S+)').Matches[0].Groups[1].Value } finally { reg unload HKLM\bloodetcher-test | Out-Null }
}

New-Item -ItemType Directory $Folder | Out-Null
$starter = Join-Path $Folder 'starter'
$windows = Join-Path $Folder 'windows'
New-Item -ItemType Directory $starter, $windows | Out-Null
try {
    $small = New-UsedDisk 'small' 20480
    $large = New-UsedDisk 'large' $Megabytes
    Test-Refusal $Iso $small 'at least \d+(\.\d+)? GB|too small' 'a disk that is too small'
    Dismount-DiskImage -ImagePath $small.Location | Out-Null
    $aged = Join-Path $Folder 'aged.iso'
    Copy-Item -LiteralPath $Iso $aged
    Set-ItemProperty -LiteralPath $aged IsReadOnly $false
    $changed = [OldWindows]::Imitate($aged)
    Assert-That ($changed -gt 0) "a copy of the ISO says that it is older, in $changed places"
    Test-Refusal $aged $large 'too old to run from a stick' 'an image that is too old'
    Remove-Item -LiteralPath $aged

    $words = Get-Words $Iso $large
    $asked = & $Program @words | Select-Object -Last 1 | ConvertFrom-Json
    Assert-That ($asked.error.code -eq 'plan_needed') "there is a plan: $($asked | ConvertTo-Json -Compress -Depth 8)"
    $result = & $Program @words --plan $asked.plan.id | Select-Object -Last 1 | ConvertFrom-Json
    Assert-That ($LASTEXITCODE -eq 0 -and $result.ok) "the stick is written and passes its audit: $($result | ConvertTo-Json -Compress -Depth 6)"
    if ($failures.Count -gt 0) { throw 'There is no stick to look at.' }

    Dismount-DiskImage -ImagePath $large.Location | Out-Null
    $disk = Connect-Own $large.Location
    $partitions = @(Get-Partition -DiskNumber $disk.Number)
    $kinds = "$($partitions | ForEach-Object { ($_ | Get-Volume).FileSystem } | Sort-Object)"
    Assert-That ($disk.PartitionStyle -eq 'MBR' -and $kinds -eq 'FAT32 NTFS') "Windows sees $kinds in a $($disk.PartitionStyle) table"
    $first = $partitions | Where-Object { ($_ | Get-Volume).FileSystem -eq 'FAT32' }
    $second = $partitions | Where-Object { ($_ | Get-Volume).FileSystem -eq 'NTFS' }
    Assert-That ($first.IsActive -and -not $second.IsActive) 'only the FAT32 partition is the active one'
    foreach ($partition in $partitions) {
        $volume = $partition | Get-Volume
        chkdsk $volume.Path.TrimEnd('\') | Out-Null
        Assert-That ($LASTEXITCODE -eq 0) "chkdsk finds nothing wrong with the $($volume.FileSystem) partition, named $($volume.FileSystemLabel), with $([int]($volume.SizeRemaining / 1GB)) GB free"
    }
    $first | Add-PartitionAccessPath -AccessPath $starter
    $second | Add-PartitionAccessPath -AccessPath $windows
    if ($isMountedHere) { Mount-DiskImage -ImagePath $Iso -NoDriveLetter | Out-Null }
    $disc = (Get-DiskImage -ImagePath $Iso | Get-Volume).Path

    $wanted = Get-Tree $disc
    $starters = @{}
    foreach ($name in $wanted.Keys) { if ($name -match '^(x64\\|x86\\)?(boot|efi)\\|^bootmgr(\.efi)?$|^sources\\boot\.wim$') { $starters[$name] = $wanted[$name] } }
    $seen = Compare-Tree (Get-Tree "$starter\") $starters
    Assert-That ("$($seen.Extra)" -eq 'bloodetcher.id bloodetcher.mgr' -and "$($seen.Different)" -eq 'sources\boot.wim' -and -not $seen.Missing) "the FAT32 partition holds $($seen.Same) files that start a computer; extra: $($seen.Extra); changed: $($seen.Different); missing: $($seen.Missing)"
    $packed = @{}
    foreach ($name in $wanted.Keys) { if ($name -match '^sources\\(install\d*\.(wim|esd|swm))$') { $packed[$Matches[1]] = $wanted[$name] } }
    $seen = Compare-Tree (Get-Tree "$windows\") $packed
    Assert-That ($seen.Same -gt 0 -and "$($seen.Extra)" -eq 'answers.xml bloodetcher.id' -and -not $seen.Different -and -not $seen.Missing) "the NTFS partition holds the packed Windows of the ISO; extra: $($seen.Extra); changed: $($seen.Different); missing: $($seen.Missing)"
    $ids = @("$starter\bloodetcher.id", "$windows\bloodetcher.id" | ForEach-Object { [IO.File]::ReadAllText($_) })
    Assert-That ($ids[0] -eq $ids[1] -and $ids[0] -match '^[0-9a-f]{32}\r\n$') "both partitions carry the same id, $($ids[0].Trim())"
    $answers = [xml][IO.File]::ReadAllText("$windows\answers.xml")
    Assert-That ($answers.unattend.settings.Count -eq 2) 'the answers for the first start are XML that Windows can read'

    $changed = Expand-Start "$starter\sources\boot.wim" 'changed'
    $original = Expand-Start "${disc}sources\boot.wim" 'original'
    $seen = Compare-Tree (Get-Tree "$changed\") (Get-Tree "$original\")
    $programs = 'Windows\System32\bloodetcher.cmd Windows\System32\bloodetcher.xml Windows\System32\winpeshl.ini'
    $new = @($seen.Extra) + @($seen.Different | Where-Object { $_ -like '*winpeshl.ini' }) | Sort-Object
    $others = @($seen.Different | Where-Object { $_ -notlike '*winpeshl.ini' })
    Assert-That ("$new" -eq $programs -and "$others" -eq 'Windows\System32\config\SYSTEM' -and -not $seen.Missing) "only our files and the registry differ among $($seen.Same) files; new: $new; changed: $others; missing: $($seen.Missing)"
    $rule = 'ControlSet001\Services\partmgr\Parameters'
    $was = Read-Hive "$original\Windows\System32\config\SYSTEM" $rule 'SanPolicy'
    $now = Read-Hive "$changed\Windows\System32\config\SYSTEM" $rule 'SanPolicy'
    Assert-That ($now -eq '0x4' -and $was -ne $now) "the Windows that starts first leaves the disks inside the computer alone: SanPolicy was $was and is $now"

    if ($Apply) {
        $install = @(Get-ChildItem "$windows\install.*")[0]
        $more = if ($install.Extension -eq '.swm') { @("/SWMFile:$windows\install*.swm") } else { @() }
        dism /English /Apply-Image "/ImageFile:$($install.FullName)" @more /Index:1 "/ApplyDir:$windows" "/ScratchDir:$Folder" | Select-Object -Last 2 | Write-Host
        Assert-That ($LASTEXITCODE -eq 0 -and (Test-Path "$windows\Windows\System32\ntoskrnl.exe")) "DISM unpacks Windows onto the stick, with $([int](($second | Get-Volume).SizeRemaining / 1GB)) GB left"
        $second | Remove-PartitionAccessPath -AccessPath $windows
        chkdsk ($second | Get-Volume).Path.TrimEnd('\') | Out-Null
        Assert-That ($LASTEXITCODE -eq 0) 'chkdsk finds nothing wrong once Windows is unpacked'
    }
} finally {
    foreach ($image in @(Get-ChildItem "$Folder\*.vhdx" | ForEach-Object FullName) + $(if ($isMountedHere) { $Iso })) { Dismount-DiskImage -ImagePath $image -ErrorAction SilentlyContinue | Out-Null }
    Remove-WindowsFiles $Folder
}
if ($failures.Count -gt 0) { Write-Host "$($failures.Count) failed"; exit 1 }
Write-Host 'The stick that Windows runs from is right'
