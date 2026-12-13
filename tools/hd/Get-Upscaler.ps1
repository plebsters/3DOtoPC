<#
Get-Upscaler.ps1 - puts the picture upscaler the launcher's "HD textures" uses
into an upscaler\ folder.

    powershell -ExecutionPolicy Bypass -File tools\hd\Get-Upscaler.ps1 [-Dest dist\upscaler]

It downloads one pinned package, Real-ESRGAN ncnn Vulkan 20220424 from the
official Real-ESRGAN v0.2.5.0 release on GitHub, checks its SHA-256 and unpacks
the program, Microsoft's OpenMP runtime it uses and three models:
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

$Stamp = "realesrgan-ncnn-vulkan-20220424"
$Pkg = @{ File = 'realesrgan-ncnn-vulkan-20220424-windows.zip'
          Url  = 'https://github.com/xinntao/Real-ESRGAN/releases/download/v0.2.5.0/realesrgan-ncnn-vulkan-20220424-windows.zip'
          Sha  = 'abc02804e17982a3be33675e4d471e91ea374e65b70167abc09e31acb412802d' }
$Keep = @('realesrgan-ncnn-vulkan.exe', 'vcomp140.dll',
          'models/realesrgan-x4plus.bin', 'models/realesrgan-x4plus.param',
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

$file = Join-Path $Downloads $Pkg.File
if (-not ((Test-Path $file) -and ((Get-FileHash $file -Algorithm SHA256).Hash -ieq $Pkg.Sha))) {
    Write-Host "Downloading the upscaler ($($Pkg.File), 45 MB)..."
    Invoke-WebRequest -Uri $Pkg.Url -OutFile $file -UseBasicParsing
    $hash = (Get-FileHash $file -Algorithm SHA256).Hash
    if ($hash -ine $Pkg.Sha) { Remove-Item -Force $file; throw "$($Pkg.File): checksum mismatch (got $hash, expected $($Pkg.Sha))" }
}
$zip = [IO.Compression.ZipFile]::OpenRead($file)
try {
    foreach ($e in $zip.Entries) {
        if ($Keep -notcontains $e.FullName) { continue }
        [IO.Compression.ZipFileExtensions]::ExtractToFile($e, (Join-Path $Dest ($e.FullName -replace '/', '\')), $true)
    }
} finally { $zip.Dispose() }
foreach ($k in $Keep) { if (-not (Test-Path (Join-Path $Dest ($k -replace '/', '\')))) { throw "missing after unpacking: $k" } }
Copy-Item (Join-Path $PSScriptRoot 'upscaler-NOTICES.txt') (Join-Path $Dest 'NOTICES.txt')
Set-Content -Path $stampFile -Value $Stamp
Write-Host "Upscaler ready: $Dest"
