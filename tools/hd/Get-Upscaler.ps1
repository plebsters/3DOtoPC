<#
Get-Upscaler.ps1 - puts the picture upscaler the launcher's "HD textures" uses
into an upscaler\ folder.

    powershell -ExecutionPolicy Bypass -File tools\hd\Get-Upscaler.ps1 [-Dest dist\upscaler]

It downloads two pinned packages and checks their SHA-256:
  - the program and Microsoft's OpenMP runtime it uses: realesrgan-ncnn-vulkan
    built from source by 3DO to PC's .github/workflows/upscaler.yml with ncnn
    20261020, with a processor path (-g -1), reads kept inside the pictures and edges mirrored
    (tools/upscaler/), from this project's pre-release upscaler-ncnn-20261020-3;
  - three models from Real-ESRGAN ncnn Vulkan 20220424, the official
    Real-ESRGAN v0.2.5.0 release (its program isn't used: on an RTX 5080 its
    driver dropped it):
    realesrgan-x4plus        detailed (photos, painted textures)
    realesrgan-x4plus-anime  drawn art (sprites, cartoon pictures)
    realesr-animevideov3-x4  fast
plus upscaler-NOTICES.txt (the licences: BSD-3-Clause, MIT). Build-App.bat runs
this (dist\upscaler), so the installer has it and nothing is downloaded on the
PCs it is installed on. The download is kept in build\downloads and reused.
#>
param(
    [string]$Dest = (Join-Path $PSScriptRoot "..\..\dist\upscaler"),
    [string]$Downloads = (Join-Path $PSScriptRoot "..\..\build\downloads")
)
$ErrorActionPreference = 'Stop'
$ProgressPreference = 'SilentlyContinue'
Add-Type -AssemblyName System.IO.Compression.FileSystem

$Stamp = "realesrgan-ncnn-vulkan-ncnn20261020-3+models-20220424"
$Pkg = @{ File = 'realesrgan-ncnn-vulkan-20220424-windows.zip'
          Url  = 'https://github.com/xinntao/Real-ESRGAN/releases/download/v0.2.5.0/realesrgan-ncnn-vulkan-20220424-windows.zip'
          Sha  = 'abc02804e17982a3be33675e4d471e91ea374e65b70167abc09e31acb412802d' }
$Prog = @{ File = 'realesrgan-ncnn-vulkan-ncnn20261020-3-windows.zip'
           Url  = 'https://github.com/plebsters/3DOtoPC/releases/download/upscaler-ncnn-20261020-3/realesrgan-ncnn-vulkan-ncnn20261020-3-windows.zip'
           Sha  = '3e2df12ac84fbe87af5e9da7c70ece85637d99415fae1be6dc468b10fbb33330' }
$ProgKeep = @('realesrgan-ncnn-vulkan.exe', 'vcomp140.dll')
$Keep = @('models/realesrgan-x4plus.bin', 'models/realesrgan-x4plus.param',
          'models/realesrgan-x4plus-anime.bin', 'models/realesrgan-x4plus-anime.param',
          'models/realesr-animevideov3-x4.bin', 'models/realesr-animevideov3-x4.param')

$Dest = [IO.Path]::GetFullPath($Dest)
$Downloads = [IO.Path]::GetFullPath($Downloads)
$stampFile = Join-Path $Dest "upscaler-version.txt"
if ((Test-Path $stampFile) -and ((Get-Content $stampFile -Raw).Trim() -eq $Stamp) -and
    (Test-Path (Join-Path $Dest "realesrgan-ncnn-vulkan.exe"))) {
    Write-Host "Upscaler already in place: $Dest"
    exit 0
}
New-Item -ItemType Directory -Force $Downloads | Out-Null
if (Test-Path $Dest) { Remove-Item -Recurse -Force $Dest }
New-Item -ItemType Directory -Force (Join-Path $Dest 'models') | Out-Null

function Get-Pinned($p, [string]$what) {
    $f = Join-Path $Downloads $p.File
    if (-not ((Test-Path $f) -and ((Get-FileHash $f -Algorithm SHA256).Hash -ieq $p.Sha))) {
        Write-Host "Downloading $what ($($p.File))..."
        Invoke-WebRequest -Uri $p.Url -OutFile $f -UseBasicParsing
        $hash = (Get-FileHash $f -Algorithm SHA256).Hash
        if ($hash -ine $p.Sha) { Remove-Item -Force $f; throw "$($p.File): checksum mismatch (got $hash, expected $($p.Sha))" }
    }
    return $f
}
function Expand-Pinned([string]$f, $names) {
    $zip = [IO.Compression.ZipFile]::OpenRead($f)
    try {
        foreach ($e in $zip.Entries) {
            if ($names -notcontains $e.FullName) { continue }
            [IO.Compression.ZipFileExtensions]::ExtractToFile($e, (Join-Path $Dest ($e.FullName -replace '/', '\')), $true)
        }
    } finally { $zip.Dispose() }
}
Expand-Pinned (Get-Pinned $Pkg "the upscaler's models (45 MB)") $Keep
Expand-Pinned (Get-Pinned $Prog "the upscaler (8 MB)") $ProgKeep
$Keep += $ProgKeep
foreach ($k in $Keep) { if (-not (Test-Path (Join-Path $Dest ($k -replace '/', '\')))) { throw "missing after unpacking: $k" } }
Copy-Item (Join-Path $PSScriptRoot 'upscaler-NOTICES.txt') (Join-Path $Dest 'NOTICES.txt')
Set-Content -Path $stampFile -Value $Stamp
Write-Host "Upscaler ready: $Dest"
