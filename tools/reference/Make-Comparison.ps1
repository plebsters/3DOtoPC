<#
  Make-Comparison.ps1 - makes a side-by-side video of a converted game and the
  same disc on the 3DO (the Opera emulator), lined up on gameplay.

  Asks for the converted game, its disc, a button script and the layout, then
  runs compare.py video. Run Setup-Reference.ps1 once first.

  Without questions:
    Make-Comparison.ps1 -Game games\Gex\Gex.exe -Disc D:\3DO\Gex.cue -Press presses\gex.txt -Layout both -Seconds 80
  Add -Hd to show the game's HD textures in the 4x panel, -Smooth for Smoothing (both off by default).
#>
param(
    [string]$Game = '',
    [string]$Disc = '',
    [string]$Press = '',
    [ValidateSet('', '1x', '4x', 'both')][string]$Layout = '',
    [int]$Seconds = 0,
    [string]$Clip = '',
    [string]$Title = '',
    [switch]$Hd,         # use the game's HD texture pack in the 4x panel (off: as the console draws it)
    [switch]$Smooth      # record with the pause menu's Smoothing on (off: the picture as drawn)
)
$ErrorActionPreference = 'Stop'
$here = Split-Path -Parent $MyInvocation.MyCommand.Path
$root = Resolve-Path (Join-Path $here '..\..')
Add-Type -AssemblyName System.Windows.Forms

function PickFile($title, $filter, $dir) {
    $d = New-Object System.Windows.Forms.OpenFileDialog
    $d.Title = $title; $d.Filter = $filter
    if ($dir -and (Test-Path $dir)) { $d.InitialDirectory = $dir }
    if ($d.ShowDialog() -ne 'OK') { throw 'Cancelled.' }
    return $d.FileName
}

# Things Setup-Reference.ps1 provides
$runner = Join-Path $here 'ref_runner.exe'
$core = Join-Path $here 'core\opera_libretro.dll'
$bios = Join-Path $here 'bios\panafz1.bin'
foreach ($f in @($runner, $core, $bios)) {
    if (-not (Test-Path $f)) { throw "Missing $f. Run tools\reference\Setup-Reference.ps1 first (and put your BIOS in tools\reference\bios)." }
}
# Python 3, as the app finds it: python first, then the py launcher with -3.
# Each is tried, since a "py" or "python" on PATH is not always Python 3 (a
# shim that runs python.exe answered "-3" with "Unknown option", so every
# -Opera comparison failed). Always an array, even with one element.
function Find-Python3 {
    foreach ($c in @(, @('python')) + @(, @('py', '-3'))) {
        if (-not (Get-Command $c[0] -ErrorAction SilentlyContinue)) { continue }
        $pre = if ($c.Count -gt 1) { @($c[1..($c.Count - 1)]) } else { @() }
        & $c[0] @pre -c "import sys; sys.exit(0 if sys.version_info[0] == 3 else 1)" *> $null
        if ($LASTEXITCODE -eq 0) { return , $c }
    }
    return , @('python')
}
$py = Find-Python3

$gamesDir = @((Join-Path $root 'games'), (Join-Path $root 'dist\games'),
              (Join-Path $env:LOCALAPPDATA 'Programs\3DO to PC\games')) | Where-Object { Test-Path $_ } | Select-Object -First 1
if (-not $Game) { $Game = PickFile 'Choose the converted game (.exe)' 'Converted game (*.exe)|*.exe' $gamesDir }
if (-not $Disc) { $Disc = PickFile "Choose the disc image of $([IO.Path]::GetFileNameWithoutExtension($Game))" '3DO disc images (*.cue;*.iso;*.chd;*.zip;*.7z;*.rar)|*.cue;*.iso;*.chd;*.zip;*.7z;*.rar|All files|*.*' '' }
if (-not $Press) {
    $presets = Join-Path $here 'presses'
    $answer = [System.Windows.Forms.MessageBox]::Show(
        "Use a button script?`n`nYes: pick a .txt from tools\reference\presses (or your own).`nNo: no buttons (intros and attract mode only).",
        'Make-Comparison', 'YesNoCancel')
    if ($answer -eq 'Cancel') { throw 'Cancelled.' }
    if ($answer -eq 'Yes') { $Press = PickFile 'Choose a button script' 'Button script (*.txt)|*.txt' $presets }
}
if (-not $Layout) {
    Write-Host ''
    Write-Host 'Layout:'
    Write-Host '  1  console | 3DO to PC 1x'
    Write-Host '  2  console | 3DO to PC 4x'
    Write-Host '  3  console | 3DO to PC 1x | 3DO to PC 4x'
    $k = Read-Host 'Choose 1, 2 or 3 [3]'
    $Layout = switch ($k) { '1' { '1x' } '2' { '4x' } default { 'both' } }
}
if ($Seconds -le 0) {
    $s = Read-Host 'How many seconds of the converted game to record (covering the button script) [80]'
    $Seconds = if ($s -match '^\d+$') { [int]$s } else { 80 }
}
if (-not $Title) { $Title = [IO.Path]::GetFileNameWithoutExtension($Game) -replace '_', ' ' }

$out = Join-Path $root ("comparisons\" + ($Title -replace '[\\/:*?"<>|]', '_'))
New-Item -ItemType Directory -Force $out | Out-Null
$cmdArgs = @((Join-Path $here 'compare.py'), 'video', '--game', $Game, '--disc', $Disc, '--frames', ($Seconds * 60),
          '--layout', $Layout, '--title', $Title, '--out', $out,
          '--runner', $runner, '--core', $core, '--system', (Join-Path $here 'bios'))
if ($Press) { $cmdArgs += @('--press', "@$Press") }
if ($Clip) { $cmdArgs += @('--clip', $Clip) }

Write-Host ''
Write-Host "Making the comparison of $Title (this takes a few minutes)..." -ForegroundColor Cyan
if ($Hd) { $cmdArgs += '--hd' }
if ($Smooth) { $cmdArgs += '--smooth' }
& $py[0] @($py | Select-Object -Skip 1) @cmdArgs
if ($LASTEXITCODE) { throw 'compare.py stopped with an error (see above).' }
$video = Get-ChildItem $out -Filter '*.mp4' | Sort-Object LastWriteTime -Descending | Select-Object -First 1
Write-Host ''
Write-Host "Done: $($video.FullName)" -ForegroundColor Green
Start-Process explorer.exe "/select,`"$($video.FullName)`""
