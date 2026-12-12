<#
  Setup-Reference.ps1 - gets everything Make-Comparison needs on Windows, once.

    - Python 3 (through winget if missing) and its numpy, scipy, matplotlib, Pillow
    - ffmpeg (through winget if missing)
    - the Opera 3DO emulator core (opera_libretro.dll): RetroArch's copy if you
      have RetroArch, else downloaded from the libretro buildbot into core\
    - ref_runner.exe, built here with the compiler 3DO to PC ships
    - checks that the BIOS is in bios\panafz1.bin

  Run it from PowerShell:  powershell -ExecutionPolicy Bypass -File tools\reference\Setup-Reference.ps1
  The emulator is only the reference for comparisons: nothing of it goes into
  3DO to PC or into converted games.
#>
$ErrorActionPreference = 'Stop'
$here = Split-Path -Parent $MyInvocation.MyCommand.Path
$root = Resolve-Path (Join-Path $here '..\..')

function Have($cmd) { return [bool](Get-Command $cmd -ErrorAction SilentlyContinue) }
function Step($msg) { Write-Host ''; Write-Host "== $msg" -ForegroundColor Cyan }

# --- Python ----------------------------------------------------------------
Step 'Python 3'
$py = $null
# python first, as the app does; a "py" on PATH is not always the launcher.
function Works($c, $a) { if (-not (Have $c)) { return $false }; & $c @a -c "import sys; sys.exit(0 if sys.version_info[0] == 3 else 1)" *> $null; return ($LASTEXITCODE -eq 0) }
if (Works 'python' @()) { $py = 'python'; $pyArgs = @() }
elseif (Works 'py' @('-3')) { $py = 'py'; $pyArgs = @('-3') }
if (-not $py) {
    if (-not (Have 'winget')) { throw 'Python 3 is missing and winget is not available. Install Python 3 from python.org, then run this again.' }
    Write-Host 'Installing Python 3 with winget...'
    winget install --id Python.Python.3.12 -e --accept-source-agreements --accept-package-agreements
    $env:Path = [Environment]::GetEnvironmentVariable('Path', 'User') + ';' + [Environment]::GetEnvironmentVariable('Path', 'Machine')
    if (Works 'python' @()) { $py = 'python'; $pyArgs = @() } elseif (Works 'py' @('-3')) { $py = 'py'; $pyArgs = @('-3') }
    else { throw 'Python was installed; close this window, open a new one and run this again.' }
}
& $py @pyArgs --version
Write-Host 'Installing numpy, scipy, matplotlib and Pillow (for this user)...'
& $py @pyArgs -m pip install --user --quiet --disable-pip-version-check numpy scipy matplotlib pillow
if ($LASTEXITCODE) { throw 'pip could not install the Python packages.' }

# --- ffmpeg ----------------------------------------------------------------
Step 'ffmpeg'
if (-not (Have 'ffmpeg')) {
    if (-not (Have 'winget')) { throw 'ffmpeg is missing and winget is not available. Install ffmpeg, add it to PATH, then run this again.' }
    Write-Host 'Installing ffmpeg with winget...'
    winget install --id Gyan.FFmpeg -e --accept-source-agreements --accept-package-agreements
    $env:Path = [Environment]::GetEnvironmentVariable('Path', 'User') + ';' + [Environment]::GetEnvironmentVariable('Path', 'Machine')
}
if (Have 'ffmpeg') { (ffmpeg -hide_banner -version | Select-Object -First 1) }
else { Write-Host 'ffmpeg was installed; open a new window before running Make-Comparison.' -ForegroundColor Yellow }

# --- Opera core ------------------------------------------------------------
Step 'Opera emulator core'
$coreDir = Join-Path $here 'core'
$core = Join-Path $coreDir 'opera_libretro.dll'
$retro = @((Join-Path $env:APPDATA 'RetroArch\cores\opera_libretro.dll'),
           'C:\RetroArch-Win64\cores\opera_libretro.dll',
           'C:\Program Files\RetroArch\cores\opera_libretro.dll') | Where-Object { Test-Path $_ } | Select-Object -First 1
if (Test-Path $core) { Write-Host "Using $core" }
elseif ($retro) { New-Item -ItemType Directory -Force $coreDir | Out-Null; Copy-Item $retro $core; Write-Host "Copied RetroArch's core from $retro" }
else {
    $url = 'https://buildbot.libretro.com/nightly/windows/x86_64/latest/opera_libretro.dll.zip'
    Write-Host "Downloading the Opera core from $url ..."
    New-Item -ItemType Directory -Force $coreDir | Out-Null
    $zip = Join-Path $coreDir 'opera_libretro.dll.zip'
    Invoke-WebRequest -Uri $url -OutFile $zip -UseBasicParsing
    Expand-Archive -Path $zip -DestinationPath $coreDir -Force
    Remove-Item $zip
    if (-not (Test-Path $core)) { throw 'The download did not contain opera_libretro.dll.' }
    Write-Host "Saved $core"
}

# --- ref_runner.exe --------------------------------------------------------
Step 'ref_runner.exe'
# The compiler 3DO to PC ships (next to the app), or else the same zig from pip.
$places = @((Join-Path $root 'toolchain\zig\zig.exe'),
            (Join-Path $root 'dist\toolchain\zig\zig.exe'),
            (Join-Path $env:LOCALAPPDATA 'Programs\3DO to PC\toolchain\zig\zig.exe'),
            (Join-Path $env:ProgramFiles '3DO to PC\toolchain\zig\zig.exe'),
            (Join-Path ${env:ProgramFiles(x86)} '3DO to PC\toolchain\zig\zig.exe'))
foreach ($k in 'HKCU:\Software\Microsoft\Windows\CurrentVersion\Uninstall\*',
               'HKLM:\Software\Microsoft\Windows\CurrentVersion\Uninstall\*',
               'HKLM:\Software\WOW6432Node\Microsoft\Windows\CurrentVersion\Uninstall\*') {
    Get-ItemProperty $k -ErrorAction SilentlyContinue | Where-Object { $_.DisplayName -like '3DO to PC*' -and $_.InstallLocation } |
        ForEach-Object { $places += (Join-Path $_.InstallLocation 'toolchain\zig\zig.exe') }
}
$zig = $places | Where-Object { $_ -and (Test-Path $_) } | Select-Object -First 1
$env:ZIG_GLOBAL_CACHE_DIR = Join-Path $here 'zig-cache'
$src = Join-Path $here 'ref_runner.c'
$exe = Join-Path $here 'ref_runner.exe'
if ($zig) {
    Write-Host "Using $zig"
    & $zig cc -O2 -o $exe $src
} else {
    Write-Host "3DO to PC's compiler wasn't found; installing the same compiler (zig) with pip..."
    & $py @pyArgs -m pip install --user --quiet --disable-pip-version-check ziglang
    if ($LASTEXITCODE) { throw 'pip could not install zig.' }
    & $py @pyArgs -m ziglang cc -O2 -o $exe $src
}
if ($LASTEXITCODE -or -not (Test-Path $exe)) { throw 'Building ref_runner.exe failed.' }
Write-Host "Built $(Join-Path $here 'ref_runner.exe')"

# --- BIOS ------------------------------------------------------------------
Step 'BIOS'
$biosDir = Join-Path $here 'bios'
New-Item -ItemType Directory -Force $biosDir | Out-Null
if (Test-Path (Join-Path $biosDir 'panafz1.bin')) { Write-Host 'Found bios\panafz1.bin' }
else {
    Write-Host "Put your console's FZ-1 BIOS here, named panafz1.bin:" -ForegroundColor Yellow
    Write-Host "  $biosDir\panafz1.bin"
    Write-Host '(Panasonic FZ-1 BIOS, dumped from your own console. 3DO to PC does not include it.)'
}
# Japanese games that check for the Kanji ROM stop on a "no Kanji ROM" message
# without it; the comparison gives Opera the first of these it finds here.
$fonts = @('panafz1-kanji.bin', 'panafz1j-kanji.bin', 'panafz10ja-anvil-kanji.bin')
$font = $fonts | Where-Object { Test-Path (Join-Path $biosDir $_) } | Select-Object -First 1
if ($font) { Write-Host "Found bios\$font (Kanji ROM, for Japanese games)" }
else {
    Write-Host 'Optional: a Japanese console''s Kanji ROM, named panafz1-kanji.bin, in the same folder.'
    Write-Host '(Some Japanese games, such as Sword & Sorcery, stop on a "no Kanji ROM" message without it.)'
}
# Discs that check the console's region: a European BIOS for PAL discs, a
# Japanese one for Japanese discs, used when present (see README.md).
foreach ($b in @('panafz10e-anvil.bin', 'panafz1j.bin')) {
    if (Test-Path (Join-Path $biosDir $b)) { Write-Host "Found bios\$b" }
}
Write-Host 'Optional: panafz10e-anvil.bin (European BIOS) and panafz1j.bin (Japanese BIOS), for discs that check the console.'

Write-Host ''
Write-Host 'Setup finished. Run Make-Comparison.bat to make a side-by-side video.' -ForegroundColor Green
