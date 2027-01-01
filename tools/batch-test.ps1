# batch-test.ps1 - converts and test-runs a whole folder of 3DO games, unattended
# (called by Batch-Test.bat). Everything runs on this PC.
#
#   1. finds a folder's disc images (.iso / .cue / .bin, or packed in .chd / .zip /
#      .7z / .rar) and game folders
#   2. converts each one into games\<Name>\ (same as Convert-3DO.bat)
#   3. runs it without a window for ~90 s of game time: first untouched, then
#      pressing Start / A / C / directions to get through menus; takes screenshots
#   4. writes batch-results\: one folder per game (log + screenshots),
#      summary.csv, report.html, and a zip of it all to send back
#
# Games already tested are skipped next time (use -Rerun to test them again),
# so it can be stopped with Ctrl+C and started again later.
#
# Options:  -Frames 5400       game frames per test (60 per second of game time)
#           -TimeoutMinutes 15 stop a test that takes longer than this
#           -ConvertTimeoutMinutes 60  stop a conversion that takes longer than this
#           -Rerun             test games again even if they have results
#           -Only "Gex*"       only games whose name matches this pattern
#           -NoPause           do not wait for Enter at the end
#           -Opera             also run each disc in the Opera emulator (tools\reference,
#                              set up with Setup-Reference.ps1) with the same buttons and
#                              score how closely the pictures match (slower: about 3x)
#           -OperaTimeoutMinutes 30  stop a comparison that takes longer than this
#           -PressFile f       the buttons to press (the TDORT_PRESS format, one or more a
#                              line), e.g. tools\play-test-presses.txt with -Frames 36000:
#                              ten minutes of random play, to find hangs and crashes
#           -Hours 8           start no more games after this long and write the report;
#                              the next run carries on (0: no limit)

param(
    [Parameter(Position = 0, ValueFromRemainingArguments = $true)][string[]]$Inputs,
    [int]$Frames = 5400,
    [int]$TimeoutMinutes = 15,
    [int]$ConvertTimeoutMinutes = 60,
    [switch]$Rerun,
    [string]$Only = '*',
    [switch]$NoPause,
    [switch]$Opera,
    [int]$OperaTimeoutMinutes = 30,
    [string]$PressFile = '',
    [double]$Hours = 0
)

$ErrorActionPreference = 'Continue'
$Root = Split-Path -Parent $PSScriptRoot

function Done([int]$code) {
    if (-not $NoPause) { Write-Host ''; Read-Host 'Press Enter to close' | Out-Null }
    exit $code
}
function Step([string]$msg) { Write-Host ''; Write-Host "== $msg" -ForegroundColor Cyan }
function Fail([string]$msg) { Write-Host "ERROR: $msg" -ForegroundColor Red }

Write-Host '3DO to PC - batch test' -ForegroundColor White

if (-not $Inputs -or $Inputs.Count -eq 0) {
    Write-Host 'Drag the folder that holds your 3DO disc images or game folders into this window, then press Enter:'
    $typed = (Read-Host).Trim().Trim('"')
    if (-not $typed) { Done 1 }
    $Inputs = @($typed)
}

# ---------------------------------------------------------------- games to test
# A game is a disc image (.iso, .cue, or a .bin with no .cue beside it), a disc
# packed in a .chd, .zip, .7z or .rar (of a multi-part RAR, its first part), or
# a folder holding a LaunchMe (the 3DO's boot program), at the top or in data\.
function Test-GameFolder([string]$dir) {
    foreach ($p in @($dir, (Join-Path $dir 'data'))) {
        if (Test-Path -LiteralPath (Join-Path $p 'LaunchMe')) { return $true }
    }
    return $false
}

$candidates = New-Object System.Collections.Generic.List[System.IO.FileSystemInfo]
foreach ($in in $Inputs) {
    $path = $in.Trim('"')
    if (-not (Test-Path -LiteralPath $path)) { Fail "Not found: $path"; continue }
    $item = Get-Item -LiteralPath $path
    if (-not $item.PSIsContainer) { $candidates.Add($item); continue }
    if (Test-GameFolder $item.FullName) { $candidates.Add($item); continue }   # one game folder
    $files = @(Get-ChildItem -LiteralPath $item.FullName -File -Recurse -Depth 2 -ErrorAction SilentlyContinue |
               Where-Object { $_.Extension -in '.iso', '.cue', '.bin', '.chd', '.zip', '.7z', '.rar' })
    foreach ($f in $files) {
        # the later parts of a multi-part RAR come along with the first
        if ($f.Extension -eq '.rar' -and $f.BaseName -match '\.part0*(\d+)$' -and [int]$Matches[1] -ne 1) { continue }
        if ($f.Extension -eq '.bin') {
            # a .bin listed by a .cue is converted through the .cue
            $cue = Join-Path $f.DirectoryName ($f.BaseName + '.cue')
            if (Test-Path -LiteralPath $cue) { continue }
            if (@(Get-ChildItem -LiteralPath $f.DirectoryName -Filter *.cue -ErrorAction SilentlyContinue).Count -gt 0) { continue }
        }
        $candidates.Add($f)
    }
    foreach ($d in @(Get-ChildItem -LiteralPath $item.FullName -Directory -ErrorAction SilentlyContinue)) {
        if (Test-GameFolder $d.FullName) { $candidates.Add($d) }
    }
}

# Same short names as convert.ps1, so the results line up with games\<Name>\.
function Get-ShortName([System.IO.FileSystemInfo]$item) {
    $base = if ($item.PSIsContainer) { $item.Name } else { $item.BaseName }
    $base = $base -replace '\.part\d+$', ''   # Game.part1.rar: a multi-part RAR
    $short = $base -replace '\s*[\(\[][^\)\]]*[\)\]]', ''
    if ($short -match '^(.+?)\s+-\s+.+$') { $short = $Matches[1] }
    $name = (($short -replace '[^A-Za-z0-9_-]', '_') -replace '_+', '_').Trim('_')
    if ($name.Length -gt 40) { $name = $name.Substring(0, 40).TrimEnd('_') }
    if (-not $name) { $name = 'Game' }
    return $name
}

# Discs of one game share its short name ("... (Disc 1 of 2)", "(Disc 2 of 2)"):
# disc 1 is converted, the others go along with --disc.
# Which copy of a disc to use when there are several: a .cue first (it knows the
# track layout), then an .iso, an extracted folder, a bare .bin, then a packed
# copy (.chd, then an archive), which has to be unpacked first.
function Get-SourceRank([System.IO.FileSystemInfo]$item) {
    if ($item.PSIsContainer) { return 2 }
    switch ($item.Extension.ToLower()) { '.cue' { 0 } '.iso' { 1 } '.bin' { 3 } '.chd' { 4 } default { 5 } }
}
# Which release of a game when a set has several (Redump: "(USA)", "(Europe)", "(Japan)",
# betas, bonus discs): the finished US or world release first, then Japan, then Europe
# (European discs can refuse an NTSC console: Wolfenstein 3D, Way of the Warrior), and
# betas, prototypes, demos and bonus discs last. Picked by name alone, "(Europe)" sorted
# first and "Icebreaker II (Bonus Disk)" (a PC disc) beat "(The Game)".
function Get-ReleaseRank([System.IO.FileSystemInfo]$item) {
    $n = $item.Name
    $r = 0
    if ($n -match '\((Beta|Proto|Prototype|Demo|Sample|Alt|Bonus[^)]*|Program|Pirate)\b') { $r += 100 }
    if ($n -match '\(([^)]*\b)?(USA|World|Canada)\b') { $r += 0 }
    elseif ($n -match '\(([^)]*\b)?(Japan|Korea|Asia)\b') { $r += 10 }
    elseif ($n -match '\(([^)]*\b)?(Europe|Germany|France|Italy|Spain|UK|Netherlands|Sweden)\b') { $r += 20 }
    else { $r += 5 }
    return $r
}
function Get-DiscNumber([System.IO.FileSystemInfo]$item) {
    if ($item.Name -match '\(Disc\s*(\d+)') { return [int]$Matches[1] }
    return 1
}
$jobs = @()
foreach ($grp in ($candidates | Group-Object { Get-ShortName $_ })) {
    $n = $grp.Name
    if ($n -notlike $Only) { continue }
    # Only a different disc number makes another disc. Copies of the same disc
    # (an .iso and a .cue of one game, two releases, a folder from an earlier
    # extract) are one disc: keep the best copy and say which were skipped.
    $byDisc = @($grp.Group | Group-Object { Get-DiscNumber $_ } | Sort-Object { [int]$_.Name })
    $picked = @()
    foreach ($d in $byDisc) {
        $best = @($d.Group | Sort-Object { Get-ReleaseRank $_ }, { Get-SourceRank $_ }, Name)
        $picked += $best[0]
        foreach ($dup in ($best | Select-Object -Skip 1)) { Write-Host "  $n : skipping $($dup.Name) (another copy of disc $($d.Name))" -ForegroundColor DarkGray }
    }
    $jobs += [pscustomobject]@{ Name = $n; Item = $picked[0]; Extra = @($picked | Select-Object -Skip 1) }
}
$jobs = @($jobs | Sort-Object Name)
if ($jobs.Count -eq 0) {
    Fail 'No 3DO games found there (looked for .iso / .cue / .bin / .chd / .zip / .7z / .rar files and folders with a LaunchMe).'
    Done 1
}
Write-Host "Found $($jobs.Count) game(s)."

# ---------------------------------------------------------------- compiler (as in convert.ps1)
Step 'Looking for the C++ compiler'
$vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
$vs = $null
if (Test-Path $vswhere) {
    $vs = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 `
        Microsoft.VisualStudio.Component.VC.CMake.Project -property installationPath | Select-Object -First 1
    if (-not $vs) {
        $vs = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 `
            -property installationPath | Select-Object -First 1
    }
}
if (-not $vs) { Fail 'Visual Studio or Build Tools with C++ was not found. Run Install-Prerequisites.bat first.'; Done 1 }
$vcvars = Join-Path $vs 'VC\Auxiliary\Build\vcvars64.bat'
cmd /c "`"$vcvars`" >nul 2>&1 && set" | ForEach-Object {
    if ($_ -match '^([^=]+)=(.*)$') { Set-Item -Path "env:$($matches[1])" -Value $matches[2] }
}
$rel = 'Common7\IDE\CommonExtensions\Microsoft\CMake'
$cmakeExe = & $vswhere -all -products * -find "$rel\CMake\bin\cmake.exe" | Select-Object -First 1
if (-not $cmakeExe -and (Test-Path "$env:ProgramFiles\CMake\bin\cmake.exe")) { $cmakeExe = "$env:ProgramFiles\CMake\bin\cmake.exe" }
$ninjaExe = & $vswhere -all -products * -find "$rel\Ninja\ninja.exe" | Select-Object -First 1
foreach ($exe in $cmakeExe, $ninjaExe) { if ($exe) { $env:Path = "$(Split-Path -Parent $exe);$env:Path" } }
if (-not (Get-Command cl -ErrorAction SilentlyContinue)) { Fail 'The C++ compiler (cl) was not found. Run Install-Prerequisites.bat first.'; Done 1 }
if (-not (Get-Command cmake -ErrorAction SilentlyContinue)) { Fail 'CMake was not found. Run Install-Prerequisites.bat first.'; Done 1 }
$gen = if (Get-Command ninja -ErrorAction SilentlyContinue) { 'Ninja' } else { 'NMake Makefiles' }

Step 'Building the converter'
$build = Join-Path $Root 'build'
$cache = Join-Path $build 'CMakeCache.txt'
if ((Test-Path $cache) -and -not (Select-String -LiteralPath $cache -SimpleMatch "CMAKE_GENERATOR:INTERNAL=$gen" -Quiet)) {
    Remove-Item -Recurse -Force $build
}
# Made before this folder was moved or renamed: CMake refuses it
$homeLine = 'CMAKE_HOME_DIRECTORY:INTERNAL=' + ([System.IO.Path]::GetFullPath($Root).TrimEnd('\', '/') -replace '\\', '/')
if ((Test-Path $cache) -and -not ((Get-Content -LiteralPath $cache) -contains $homeLine)) {
    Remove-Item -Recurse -Force $build
}
if (-not (Test-Path $cache)) {
    cmake -S $Root -B $build -G $gen -DCMAKE_BUILD_TYPE=Release -DTDO_BUILD_TESTS=OFF
    if ($LASTEXITCODE -ne 0) { Fail 'CMake configure failed (see above).'; Done 1 }
}
cmake --build $build --target 3DOtoPC_cli
if ($LASTEXITCODE -ne 0) { Fail 'Building the converter failed (see above).'; Done 1 }
$converter = Join-Path $build '3DO to PC CLI.exe'

# ---------------------------------------------------------------- test settings
# Screenshots at 5 points; the last two show whether the screen still changes.
$snapFrames = @(600, [int]($Frames * 0.35), [int]($Frames * 0.6), [int]($Frames * 0.85), ($Frames - 30)) |
              Where-Object { $_ -gt 0 -and $_ -lt $Frames } | Sort-Object -Unique
# Buttons: nothing for the first 30 s (logos, intros, attract mode), then a
# routine every 2.5 s that gets most games through title screens and menus.
$routine = @('P', 'A', 'A', 'C', 'D', 'A', 'P', 'A', 'r', 'A', 'B', 'A')
# Play/Pause is Start on title screens but Pause in play. Pressing it in
# pairs (Dec 7 batch) only moved which games ended paused, so presses are
# single again and the game watches for a pause screen instead
# (TDORT_AUTO_RESUME, set below): when the picture freezes right after a
# Play/Pause press, it presses Play/Pause once more.
$press = @()
$i = 0
for ($f = 1800; $f -lt $Frames - 60; $f += 150) {
    $b = $routine[$i % $routine.Count]
    $press += "$f-$($f + 6):$b"
    $i++
}
$pressSpec = $press -join ','
if ($PressFile) {
    if (-not (Test-Path -LiteralPath $PressFile)) { Fail "Not found: $PressFile"; Done 1 }
    $pressSpec = '@' + (Resolve-Path -LiteralPath $PressFile).ProviderPath
}

$gamesDir = Join-Path $Root 'games'
$results = Join-Path $Root 'batch-results'
New-Item -ItemType Directory -Force -Path $gamesDir, $results | Out-Null
Add-Type -AssemblyName System.Drawing -ErrorAction SilentlyContinue

function Save-Png([string]$bmp, [string]$png) {
    try {
        $img = [System.Drawing.Image]::FromFile($bmp)
        try { $img.Save($png, [System.Drawing.Imaging.ImageFormat]::Png) } finally { $img.Dispose() }
        Remove-Item -LiteralPath $bmp -Force
        return $png
    } catch {
        return $bmp   # keep the .bmp if it cannot be converted
    }
}

function Get-FileHashOrEmpty([string]$p) {
    if ($p -and (Test-Path -LiteralPath $p)) { return (Get-FileHash -LiteralPath $p -Algorithm MD5).Hash }
    return ''
}

# Reads a game's tdort.log and sums up what happened.
function Get-LogFacts([string]$log) {
    $facts = [ordered]@{ Frames = 0; Cels = 0; Crash = ''; Exited = $false; Problems = @() }
    if (-not (Test-Path -LiteralPath $log)) { return $facts }
    $lines = @(Get-Content -LiteralPath $log -ErrorAction SilentlyContinue)
    if ($lines.Count -eq 0) { return $facts }
    # A program can restart the console and go on in the same log: the frames
    # of each start add up, and only the last one's end counts.
    $before = 0; $start = 0
    for ($k = 0; $k -lt $lines.Count; $k++) {
        $l = $lines[$k]
        if ($l -match '^the program restarted the console') { $before = $facts.Frames; $start = $k }
        if ($l -match '^frame (\d+):') {
            $facts.Frames = $before + [int]$Matches[1]
            if ($l -match 'cels=(\d+)') { $facts.Cels = [int]$Matches[1] }
        }
    }
    $ci = [Array]::FindIndex([string[]]$lines, [Predicate[string]] { param($x) $x -match '== CRASH ==' })
    if ($ci -ge 0) {
        $reason = $lines[($ci + 1)..([Math]::Min($ci + 2, $lines.Count - 1))] -join ' '
        $facts.Crash = ($reason -replace '\s+', ' ').Trim()
    }
    # The game's main program ending means the game quit (the log ends the
    # same way whether it quit or the test's frame limit was reached).
    if (@($lines[$start..($lines.Count - 1)] | Where-Object { $_ -match '^task "LaunchMe" ended|^guest exit\(-?\d+\) from "LaunchMe"|^exit\(\) from the main program' }).Count -gt 0) { $facts.Exited = $true }
    # Missing or unsupported OS features, without addresses/arguments, once each.
    $facts.Problems = @($lines | Where-Object {
            $_ -match 'unimplemented|HLE stub|not supported|bad device|CreateIOReq: bad|unknown (tag|device|command)|failed'
        } | ForEach-Object {
            # keep what is missing (SWI number, folio call), drop addresses, arguments and results
            ($_ -replace '\(.*\)', '(...)' -replace '\s*->.*$', '' -replace '\b[0-9A-F]{8}\b', '#' -replace '-?\b\d{5,}\b', '#').Trim()
        } |
        Sort-Object -Unique)
    return $facts
}

# ---------------------------------------------------------------- Opera (optional)
$operaReady = $false
$refDir = Join-Path $Root 'tools\reference'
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
if ($Opera) {
    # (compare.py finds the Opera core itself: tools\reference\core or RetroArch's cores.)
    $need = @((Join-Path $refDir 'ref_runner.exe'), (Join-Path $refDir 'bios\panafz1.bin'))
    $missing = @($need | Where-Object { -not (Test-Path -LiteralPath $_) })
    if (-not (Get-Command $py[0] -ErrorAction SilentlyContinue)) { $missing += 'Python' }
    if ($missing.Count) {
        $list = $missing -join ', '
        Fail "-Opera needs the reference tools: run tools\reference\Setup-Reference.ps1 first (missing: $list). Testing without it."
    } else { $operaReady = $true; Write-Host 'Each game is also compared with the Opera emulator.' }
}

# ---------------------------------------------------------------- run
$n = 0
$batchStart = Get-Date
foreach ($job in $jobs) {
    $n++
    $name = $job.Name
    $resDir = Join-Path $results $name
    $resFile = Join-Path $resDir 'result.json'
    # A game that couldn't be converted or wasn't tested is tried again on the
    # next run; one that ran is kept (use -Rerun to test everything again).
    if ((Test-Path $resFile) -and -not $Rerun) {
        $prev = (Get-Content -LiteralPath $resFile -Raw -ErrorAction SilentlyContinue | ConvertFrom-Json -ErrorAction SilentlyContinue).Status
        if ($prev -ne 'Conversion failed' -and $prev -ne 'Not tested') { Write-Host "[$n/$($jobs.Count)] $name - already tested, skipping"; continue }
    }
    if ($Hours -gt 0 -and ((Get-Date) - $batchStart).TotalHours -ge $Hours) {
        Write-Host ''
        Write-Host "The time limit of $Hours hours is up, before $name. Run it again to carry on from there." -ForegroundColor Yellow
        break
    }
    New-Item -ItemType Directory -Force -Path $resDir | Out-Null
    Get-ChildItem -LiteralPath $resDir -File -ErrorAction SilentlyContinue | Remove-Item -Force

    $started = Get-Date
    $srcName = if ($job.Extra.Count) { "$($job.Item.Name) (+$($job.Extra.Count) more disc$(if ($job.Extra.Count -gt 1) {'s'}))" } else { $job.Item.Name }
    $res = [ordered]@{ Game = $name; Source = $srcName; Status = ''; Detail = ''; Frames = 0; Cels = 0;
                       ScreenChanges = ''; Minutes = 0; Diagnosis = ''; Problems = @(); OperaMatch = ''; OperaDiff = '' }

    Step "[$n/$($jobs.Count)] $name  ($($job.Item.Name))"
    # A converted game takes a few hundred MB (its build and the disc's files).
    # With the drive nearly full the converter fails at once and writes nothing,
    # so say so instead of reporting a failed conversion (the Dec 6 batch lost
    # 302 games that way).
    $drive = [System.IO.Path]::GetPathRoot([System.IO.Path]::GetFullPath($gamesDir))
    $freeGB = [Math]::Round(([System.IO.DriveInfo]::new($drive)).AvailableFreeSpace / 1GB, 1)
    if ($freeGB -lt 3) {
        $res.Status = 'Not tested'
        $res.Detail = "Only $freeGB GB free on $drive - free some space (old games folders can go) and run the batch again; it picks up the games not tested"
        Write-Host "$($res.Status): $($res.Detail)" -ForegroundColor Red
        ($res | ConvertTo-Json -Depth 4) | Set-Content -LiteralPath $resFile -Encoding UTF8
        continue
    }
    $out = Join-Path $gamesDir $name
    New-Item -ItemType Directory -Force -Path $out | Out-Null
    # Windows Defender can quarantine the unsigned converter in the middle of a
    # run (it starts hundreds of compilers and writes hundreds of programs);
    # every conversion after that failed at once without a word. Stop instead.
    if (-not (Test-Path -LiteralPath $converter)) {
        Remove-Item -LiteralPath $resDir -Recurse -Force -ErrorAction SilentlyContinue
        Fail "The converter ($converter) is gone: most likely your antivirus quarantined it. Restore it (Windows Security > Protection history), add the '3DO to PC' folder to the antivirus exclusions, and run the batch again: it carries on from $name."
        break
    }
    $convArgs = @('convert', $job.Item.FullName, $out, '--name', $name, '--runtime', (Join-Path $Root 'runtime'))
    foreach ($d in $job.Extra) { $convArgs += @('--disc', $d.FullName) }
    if ($job.Extra.Count) { Write-Host "$($job.Extra.Count + 1) discs" }
    $hints = Join-Path $out 'interp_hits.txt'
    if (Test-Path $hints) { $convArgs += @('--hints', $hints) }
    $convLog = Join-Path $out 'convert.log'
    Write-Host "Converting (a few minutes; stopped after $ConvertTimeoutMinutes)..."
    # Run the converter as its own process so a conversion that hangs can be
    # stopped (with the compiler processes it started) and the batch goes on.
    $quoted = ($convArgs | ForEach-Object { if ($_ -match '[\s"]') { '"' + ($_ -replace '"', '\"') + '"' } else { $_ } }) -join ' '
    $convErr = "$convLog.err"
    $cp = Start-Process -FilePath $converter -ArgumentList $quoted -PassThru -NoNewWindow `
                        -RedirectStandardOutput $convLog -RedirectStandardError $convErr
    $null = $cp.Handle
    $convDone = $cp.WaitForExit($ConvertTimeoutMinutes * 60 * 1000)
    if (-not $convDone) {
        & taskkill.exe /PID $cp.Id /T /F *> $null
        Start-Sleep -Seconds 2
    }
    if (Test-Path -LiteralPath $convErr) {
        Get-Content -LiteralPath $convErr -ErrorAction SilentlyContinue | Add-Content -LiteralPath $convLog
        Remove-Item -LiteralPath $convErr -ErrorAction SilentlyContinue
    }
    $convCode = if ($convDone) { $cp.ExitCode } else { -1 }
    $exe = Join-Path $out "$name.exe"
    if (-not $convDone) {
        $res.Status = 'Conversion timed out'
        $last = (Get-Content -LiteralPath $convLog -ErrorAction SilentlyContinue | Select-Object -Last 1) -as [string]
        $res.Detail = "Still converting after $ConvertTimeoutMinutes minutes; last step: $last"
        Copy-Item -LiteralPath $convLog -Destination $resDir -ErrorAction SilentlyContinue
    } elseif ($convCode -ne 0 -or -not (Test-Path $exe)) {
        $res.Status = 'Conversion failed'
        $res.Detail = ((Get-Content -LiteralPath $convLog -ErrorAction SilentlyContinue |
                        Where-Object { $_ -match 'error|fail' } | Select-Object -First 1) -as [string])
        if (-not $res.Detail) {
            $drive = [System.IO.Path]::GetPathRoot([System.IO.Path]::GetFullPath($out))
            $freeGB = [Math]::Round(([System.IO.DriveInfo]::new($drive)).AvailableFreeSpace / 1GB, 1)
            $last = (Get-Content -LiteralPath $convLog -ErrorAction SilentlyContinue | Select-Object -Last 1) -as [string]
            $res.Detail = if ($last) { "Converter exit code $convCode; last line: $last; $freeGB GB free on $drive" }
                          else { "The converter stopped at once (exit code $convCode) without writing anything; $freeGB GB free on $drive" }
        }
        Copy-Item -LiteralPath $convLog -Destination $resDir -ErrorAction SilentlyContinue
    } else {
        Write-Host "Running for $Frames frames without a window..."
        Get-ChildItem -LiteralPath $out -Filter 'snap_*.bmp' -ErrorAction SilentlyContinue | Remove-Item -Force
        $log = Join-Path $out 'tdort.log'
        Remove-Item -LiteralPath $log -ErrorAction SilentlyContinue
        Remove-Item -LiteralPath (Join-Path $out 'nvram') -Recurse -Force -ErrorAction SilentlyContinue   # start without saves
        $env:TDORT_FRAMES = "$Frames"
        $env:TDORT_SNAP = ($snapFrames -join ',')
        $env:TDORT_PRESS = $pressSpec
        $env:TDORT_AUTO_RESUME = '1'
        $env:TDORT_AUDIO_STATUS = '1'          # status lines for the whole run, not just the first minute
        $p = Start-Process -FilePath $exe -ArgumentList '--headless' -WorkingDirectory $out -PassThru -WindowStyle Hidden
        $null = $p.Handle                       # needed for ExitCode to be readable after it ends
        $finished = $p.WaitForExit($TimeoutMinutes * 60 * 1000)
        if (-not $finished) { try { $p.Kill() } catch {} ; Start-Sleep -Seconds 1 }
        Remove-Item Env:TDORT_FRAMES, Env:TDORT_SNAP, Env:TDORT_PRESS, Env:TDORT_AUTO_RESUME, Env:TDORT_AUDIO_STATUS -ErrorAction SilentlyContinue

        $facts = Get-LogFacts $log
        $res.Frames = $facts.Frames; $res.Cels = $facts.Cels; $res.Problems = $facts.Problems
        foreach ($s in $snapFrames) {
            $bmp = Join-Path $out "snap_$s.bmp"
            if (Test-Path -LiteralPath $bmp) { $null = Save-Png $bmp (Join-Path $resDir "snap_$s.png") }
        }
        # Any screenshot that could not be converted to PNG goes along as .bmp
        Get-ChildItem -LiteralPath $out -Filter 'snap_*.bmp' -ErrorAction SilentlyContinue | Move-Item -Destination $resDir -Force
        $lastTwo = @(Get-ChildItem -LiteralPath $resDir -Filter 'snap_*' | Sort-Object { [int]($_.BaseName -replace '\D', '') } | Select-Object -Last 2)
        if ($lastTwo.Count -eq 2) {
            $res.ScreenChanges = if ((Get-FileHashOrEmpty $lastTwo[0].FullName) -eq (Get-FileHashOrEmpty $lastTwo[1].FullName)) { 'no' } else { 'yes' }
        }

        # The runtime's own diagnosis (tdort_report.txt): its VERDICT line says
        # why the game stalled or crashed, with what each thread waits on.
        $report = Join-Path $out 'tdort_report.txt'
        if (Test-Path $report) {
            $v = Select-String -LiteralPath $report -Pattern '^VERDICT: (.*)$' | Select-Object -First 1
            if ($v) { $res.Diagnosis = $v.Matches[0].Groups[1].Value }
        }
        $verdict = ($res.Diagnosis -split ':')[0].Trim()

        if (-not (Test-Path $log))      { $res.Status = 'No log';  $res.Detail = 'The game wrote no tdort.log (crashed on start-up?)' }
        elseif (-not $finished)         { $res.Status = 'Timed out'; $res.Detail = "Still running after $TimeoutMinutes minutes" }
        elseif ($facts.Crash)           { $res.Status = 'Crashed'; $res.Detail = $facts.Crash }
        elseif ($facts.Exited -and $facts.Frames -lt $Frames - 240) { $res.Status = 'Exited'; $res.Detail = 'The game ended by itself' }
        elseif ($p.ExitCode -ne 0 -and $facts.Frames -lt $Frames - 240) { $res.Status = 'Crashed'; $res.Detail = "Program stopped early (exit code $($p.ExitCode))" }
        elseif (@(Get-ChildItem -LiteralPath $resDir -Filter 'snap_*' -ErrorAction SilentlyContinue).Count -eq 0) {
            $res.Status = 'Stopped early'; $res.Detail = 'The game stopped before the first screenshot'
        }
        # The runtime watched the whole run; two screenshots can only guess. Its
        # verdict decides the status, so Status and Diagnosis always agree
        # (they used to disagree in two dozen games of a batch: a blinking
        # cursor read as running, a menu waiting for input as stuck).
        elseif ($verdict -eq 'RUNNING')  { $res.Status = 'Running'; $res.Detail = 'Still running and drawing at the end of the test' }
        elseif ($verdict -like 'WAITING FOR INPUT*') { $res.Status = 'Waiting for input'; $res.Detail = 'A still picture, but the game was reading the controller to the end (a menu or title screen)' }
        elseif ($verdict -eq 'BLACK SCREEN') { $res.Status = 'Black screen'; $res.Detail = 'The screen was black at the end, though the game was reading the controller (the buttons may have chosen Quit)' }
        elseif ($verdict -eq 'STALLED')  { $res.Status = 'Stalled'; $res.Detail = 'The picture stopped changing and the game was not waiting for input' }
        elseif ($verdict -eq 'DEADLOCK') { $res.Status = 'Deadlock'; $res.Detail = 'Every thread was waiting and nothing could wake them' }
        elseif ($verdict -eq 'EXITED')   { $res.Status = 'Exited'; $res.Detail = 'The game ended by itself' }
        elseif ($verdict -like 'CRASH*') { $res.Status = 'Crashed'; $res.Detail = $res.Diagnosis }
        elseif ($res.ScreenChanges -eq 'no') { $res.Status = 'Screen stuck'; $res.Detail = 'The last two screenshots are identical' }
        else                            { $res.Status = 'Running'; $res.Detail = 'Still running and drawing at the end of the test' }

        if (Test-Path $log) { Copy-Item -LiteralPath $log -Destination $resDir }
        if (Test-Path $report) { Copy-Item -LiteralPath $report -Destination $resDir }
        # A failed AllocMem is how some games size their memory (Doom asks for
        # ever smaller blocks until one fails), so it is a problem only for a
        # game that did not end up running or waiting for input.
        if ($res.Status -eq 'Running' -or $res.Status -eq 'Waiting for input') {
            $res.Problems = @($res.Problems | Where-Object { $_ -notmatch '^AllocMem\(' })
        }
        if ($res.Status -ne 'Running') { Copy-Item -LiteralPath $convLog -Destination $resDir -ErrorAction SilentlyContinue }

        # -Opera: the same disc and buttons in the Opera emulator, lined up by
        # sound and picture (compare.py run); summary.json gives how many
        # frames look the same (small thumbnails) once the console has booted.
        if ($operaReady -and $job.Item -is [System.IO.FileInfo]) {
            Write-Host 'Comparing with the Opera emulator...'
            $cmpOut = Join-Path $resDir 'opera'
            $pyPre = if ($py.Count -gt 1) { @($py[1..($py.Count - 1)]) } else { @() }
            $cmpArgs = $pyPre + @((Join-Path $refDir 'compare.py'), 'run', '--game', $exe, '--disc', $job.Item.FullName,
                                                      '--frames', "$Frames", '--press', $pressSpec, '--out', $cmpOut, '--title', $name,
                                                      '--converter', $converter)
            $cmpArgs = @($cmpArgs | Where-Object { $_ -ne $null -and $_ -ne '' })
            $qa = ($cmpArgs | ForEach-Object { if ($_ -match '[\s"]') { '"' + ($_ -replace '"', '\"') + '"' } else { $_ } }) -join ' '
            $cmpLog = Join-Path $resDir 'opera.log'
            $op = Start-Process -FilePath $py[0] -ArgumentList $qa -PassThru -NoNewWindow -RedirectStandardOutput $cmpLog -RedirectStandardError "$cmpLog.err"
            $null = $op.Handle
            if (-not $op.WaitForExit($OperaTimeoutMinutes * 60 * 1000)) { & taskkill.exe /PID $op.Id /T /F *> $null }
            if (Test-Path -LiteralPath "$cmpLog.err") { Get-Content -LiteralPath "$cmpLog.err" | Add-Content -LiteralPath $cmpLog; Remove-Item -LiteralPath "$cmpLog.err" }
            $sum = Join-Path $cmpOut 'summary.json'
            if (Test-Path -LiteralPath $sum) {
                $sj = Get-Content -LiteralPath $sum -Raw | ConvertFrom-Json
                $res.OperaMatch = $sj.matching_pct; $res.OperaDiff = $sj.mean_diff
                Write-Host "Opera: $($sj.matching_pct)% of frames match (mean difference $($sj.mean_diff))"
            } else { $res.OperaMatch = 'failed'; Write-Host 'Opera comparison failed (see opera.log)' -ForegroundColor Yellow }
            # The recordings (about 70 MB a game) stay out of the results zip;
            # the report, its pictures and summary.json are what is sent back.
            foreach ($d in 'converted', 'emulator', 'probe_converted', 'probe_emulator') {
                Remove-Item -LiteralPath (Join-Path $cmpOut $d) -Recurse -Force -ErrorAction SilentlyContinue
            }
        }
    }
    $res.Minutes = [Math]::Round(((Get-Date) - $started).TotalMinutes, 1)
    $color = switch ($res.Status) { 'Running' { 'Green' } 'Waiting for input' { 'Green' } 'Screen stuck' { 'Yellow' } 'Black screen' { 'Yellow' } default { 'Red' } }
    Write-Host "$($res.Status): $($res.Detail)" -ForegroundColor $color
    if ($res.Diagnosis -and $res.Status -ne 'Running') { Write-Host "  Diagnosis: $($res.Diagnosis)" -ForegroundColor DarkGray }
    ($res | ConvertTo-Json -Depth 4) | Set-Content -LiteralPath $resFile -Encoding UTF8
}

# ---------------------------------------------------------------- report
Step 'Writing the report'
$all = @(Get-ChildItem -LiteralPath $results -Directory | ForEach-Object {
        $f = Join-Path $_.FullName 'result.json'
        if (Test-Path $f) { Get-Content -LiteralPath $f -Raw | ConvertFrom-Json }
    } | Sort-Object Game)

$all | Select-Object Game, Status, Detail, Diagnosis, Frames, Cels, ScreenChanges, Minutes, OperaMatch, OperaDiff, Source,
    @{ n = 'Problems'; e = { ($_.Problems -join ' | ') } } |
    Export-Csv -LiteralPath (Join-Path $results 'summary.csv') -NoTypeInformation -Encoding UTF8

# Missing OS features across all games, most common first.
$counts = @{}
foreach ($r in $all) { foreach ($p in @($r.Problems)) { if ($p) { $counts[$p] = 1 + [int]$counts[$p] } } }
$top = $counts.GetEnumerator() | Sort-Object Value -Descending
$lines = @($top | ForEach-Object { '{0,4} games  {1}' -f $_.Value, $_.Key })
# Then each game that didn't keep running, with the runtime's diagnosis.
$lines += ''
$lines += 'Diagnosis of each game that crashed, stalled or stopped:'
foreach ($r in ($all | Where-Object { $_.Status -ne 'Running' -and $_.Status -ne 'Waiting for input' })) {
    $lines += ''
    $lines += "$($r.Game)  [$($r.Status)]"
    $lines += "  $(if ($r.Diagnosis) { $r.Diagnosis } else { $r.Detail })"
}
$lines | Set-Content -LiteralPath (Join-Path $results 'problems.txt') -Encoding UTF8

$enc = { param($s) [System.Net.WebUtility]::HtmlEncode([string]$s) }
$byStatus = $all | Group-Object Status | Sort-Object Count -Descending
$rows = foreach ($r in $all) {
    $imgs = (Get-ChildItem -LiteralPath (Join-Path $results $r.Game) -Filter 'snap_*' -ErrorAction SilentlyContinue |
             Sort-Object { [int]($_.BaseName -replace '\D', '') } |
             ForEach-Object { "<img src=`"$($r.Game)/$($_.Name)`" title=`"$($_.BaseName)`">" }) -join ''
    $cls = switch ($r.Status) { 'Running' { 'ok' } 'Waiting for input' { 'ok' } 'Screen stuck' { 'warn' } 'Black screen' { 'warn' } default { 'bad' } }
    # -Opera runs: a link to the game's comparison report (built here, not inside the row's string)
    $operaLink = ''
    if ("$($r.OperaMatch)" -ne '') { $operaLink = ', <a href="' + $r.Game + '/opera/report.html">Opera match ' + $r.OperaMatch + '%</a>' }
    "<tr><td><b>$(& $enc $r.Game)</b><br><small>$(& $enc $r.Source)</small></td><td class=$cls>$(& $enc $r.Status)</td><td>$(& $enc $r.Detail)$(if ($r.Diagnosis -and $r.Status -ne 'Running') { "<br><small class=diag>$(& $enc $r.Diagnosis)</small>" })<br><small>frame $($r.Frames), $($r.Cels) sprites, $($r.Minutes) min$operaLink</small></td><td class=imgs>$imgs</td></tr>"
}
$html = @"
<!DOCTYPE html><html><head><meta charset="utf-8"><title>3DO to PC batch test</title>
<style>body{font-family:Segoe UI,sans-serif;background:#16161c;color:#eee;margin:24px}table{border-collapse:collapse;width:100%}
td{border-bottom:1px solid #333;padding:8px;vertical-align:top}.diag{color:#9ab}.ok{color:#6c6}.warn{color:#eb4}.bad{color:#f66}
.imgs img{width:160px;margin:0 4px 4px 0;image-rendering:pixelated}small{color:#999}h1{font-weight:600}</style></head><body>
<h1>3DO to PC batch test</h1><p>$(Get-Date -Format 'yyyy-MM-dd HH:mm') &middot; $($all.Count) games &middot;
$(($byStatus | ForEach-Object { "$($_.Count) $($_.Name)" }) -join ' &middot; ')</p>
<table><tr><th align=left>Game</th><th align=left>Result</th><th align=left>Details</th><th align=left>Screenshots</th></tr>
$($rows -join "`n")
</table></body></html>
"@
Set-Content -LiteralPath (Join-Path $results 'report.html') -Value $html -Encoding UTF8

$zip = Join-Path $Root ("batch-results-{0}.zip" -f (Get-Date -Format 'yyyy-MM-dd_HHmm'))
Compress-Archive -Path (Join-Path $results '*') -DestinationPath $zip -Force
Write-Host ''
$byStatus | ForEach-Object { Write-Host ("  {0,4}  {1}" -f $_.Count, $_.Name) }
Write-Host ''
Write-Host "Report: $(Join-Path $results 'report.html')"
Write-Host "Send me: $zip" -ForegroundColor Yellow
Start-Process (Join-Path $results 'report.html')
Start-Process explorer.exe -ArgumentList "/select,`"$zip`""
Done 0
