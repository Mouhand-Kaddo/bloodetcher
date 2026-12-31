<#
.SYNOPSIS
Draws app/icon.ico from assets/icon.svg with Microsoft Edge. Run it after the drawing changes.
#>
Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'
$root = Split-Path $PSScriptRoot
$edge = Join-Path ${env:ProgramFiles(x86)} 'Microsoft\Edge\Application\msedge.exe'
$folder = Join-Path ([IO.Path]::GetTempPath()) "bloodetcher-icon-$PID"
$sizes = 16, 20, 24, 32, 40, 48, 64, 128, 256
New-Item -ItemType Directory $folder | Out-Null
Add-Type -AssemblyName System.Drawing
try {
    $drawing = [IO.File]::ReadAllText("$root/assets/icon.svg")
    foreach ($size in $sizes) {
        $sized = $drawing.Replace('<svg ', "<svg width='$size' height='$size' style='display:block' ")
        [IO.File]::WriteAllText("$folder/$size.html", "<body style='margin:0;overflow:hidden'>$sized</body>")
        Start-Process $edge -WindowStyle Hidden -ArgumentList @(
            '--headless', '--disable-gpu', '--no-first-run', "--user-data-dir=$folder\profile$size", '--default-background-color=00000000'
            '--hide-scrollbars', '--force-device-scale-factor=1', '--window-size=512,512', "--screenshot=$folder\$size.png", "file:///$folder/$size.html"
        )
    }
    $clock = [Diagnostics.Stopwatch]::StartNew()
    $file = [IO.MemoryStream]::new()
    $writer = [IO.BinaryWriter]::new($file)
    foreach ($word in 0, 1, $sizes.Count) { $writer.Write([uint16]$word) }
    $pictures = foreach ($size in $sizes) {
        $shot = $null
        while (-not $shot) {
            try { $shot = [Drawing.Bitmap]::new("$folder\$size.png") } catch { if ($clock.Elapsed.TotalSeconds -gt 60) { throw "Edge drew no picture of $size pixels" } }
            Start-Sleep -Milliseconds 100
        }
        $cut = $shot.Clone([Drawing.Rectangle]::new(0, 0, $size, $size), [Drawing.Imaging.PixelFormat]::Format32bppArgb)
        $png = [IO.MemoryStream]::new()
        $cut.Save($png, [Drawing.Imaging.ImageFormat]::Png)
        $cut.Dispose()
        $shot.Dispose()
        , $png.ToArray()
    }
    $at = 6 + 16 * $sizes.Count
    for ($i = 0; $i -lt $sizes.Count; $i++) {
        $side = [byte]($sizes[$i] % 256)
        $writer.Write([byte[]]($side, $side, 0, 0, 1, 0, 32, 0))
        $writer.Write([uint32]$pictures[$i].Length)
        $writer.Write([uint32]$at)
        $at += $pictures[$i].Length
    }
    foreach ($picture in $pictures) { $writer.Write([byte[]]$picture) }
    [IO.File]::WriteAllBytes("$root/app/icon.ico", $file.ToArray())
    Write-Host "Drew app/icon.ico, $($file.Length) bytes"
} finally {
    Start-Sleep -Milliseconds 500
    Remove-Item $folder -Recurse -Force -ErrorAction SilentlyContinue
}
