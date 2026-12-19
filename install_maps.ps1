param(
    [switch]$Force
)

$ErrorActionPreference = 'Stop'
[Net.ServicePointManager]::SecurityProtocol = [Net.SecurityProtocolType]::Tls12

$AddonRoot = Split-Path -Parent $MyInvocation.MyCommand.Path
$DataDir   = Join-Path $AddonRoot 'data'
$MapsDir   = Join-Path $DataDir 'maps'
$RemapDir  = Join-Path $MapsDir 'remapster'
$AnnotDir  = Join-Path $MapsDir 'annotated'
$TempDir   = Join-Path $MapsDir '_tmp'

New-Item -ItemType Directory -Force -Path $DataDir, $MapsDir, $RemapDir, $AnnotDir | Out-Null

function Download-File {
    param([string]$Url, [string]$OutFile, [string]$Label)
    Write-Host "Downloading $Label..." -ForegroundColor Cyan
    $curl = Get-Command curl.exe -ErrorAction SilentlyContinue
    if ($curl) {
        & curl.exe -L --fail --retry 3 --progress-bar -o $OutFile $Url
        if ($LASTEXITCODE -ne 0) {
            throw "curl.exe failed for $Label (exit $LASTEXITCODE)"
        }
    } else {
        Invoke-WebRequest -Uri $Url -OutFile $OutFile -Headers @{ 'User-Agent' = 'QuetzUI-MapInstaller' }
    }
}

# 1. Coordinate calibration table (map.ini)
$MapIniPath = Join-Path $DataDir 'map.ini'
if ($Force -or -not (Test-Path $MapIniPath) -or (Get-Item $MapIniPath).Length -lt 10000) {
    $MapIniUrl = 'https://raw.githubusercontent.com/KenshiDRK/mappy--Kenshi-Version/master/Maps/map.ini'
    Download-File -Url $MapIniUrl -OutFile $MapIniPath -Label 'map.ini (zone coordinate calibration)'
    Write-Host ("  Saved map.ini ({0:N0} bytes)" -f (Get-Item $MapIniPath).Length) -ForegroundColor Green
} else {
    Write-Host "map.ini already present (use -Force to re-download)." -ForegroundColor DarkGray
}

New-Item -ItemType Directory -Force -Path $TempDir | Out-Null

try {
    # 2. Remapster 1024px HD Map Pack 1+2 (DATs)
    $RemapExisting = @(Get-ChildItem -Path $RemapDir -Recurse -Filter '*.DAT' -ErrorAction SilentlyContinue).Count
    if ($Force -or $RemapExisting -lt 10) {
        $RemapZip = Join-Path $TempDir 'remapster-dats-pack-1-2-1024.zip'
        $RemapUrl = 'https://github.com/AkadenTK/remapster_maps/releases/download/map_pack/remapster-dats-pack-1-2-1024.zip'
        Download-File -Url $RemapUrl -OutFile $RemapZip -Label 'Remapster 1024px HD Map Pack 1+2 (~199 MB)'
        Write-Host "Extracting Remapster DATs to $RemapDir..." -ForegroundColor Cyan
        if ($Force) {
            Remove-Item -Path (Join-Path $RemapDir '*') -Recurse -Force -ErrorAction SilentlyContinue
        }
        $ExtractTmp = Join-Path $TempDir 'remap_extract'
        if (Test-Path $ExtractTmp) { Remove-Item -Path $ExtractTmp -Recurse -Force }
        Expand-Archive -Path $RemapZip -DestinationPath $ExtractTmp -Force
        $dats = Get-ChildItem -Path $ExtractTmp -Recurse -File | Where-Object { $_.Extension -match '^\.dat$' }
        $idx = 0
        foreach ($d in $dats) {
            $rel = $d.FullName.Substring($ExtractTmp.Length).TrimStart('\', '/')
            $dst = Join-Path $RemapDir $rel
            $dstParent = Split-Path -Parent $dst
            if (-not (Test-Path $dstParent)) { New-Item -ItemType Directory -Force -Path $dstParent | Out-Null }
            Move-Item -Path $d.FullName -Destination $dst -Force
            $idx++
        }
        Write-Host "  Installed $idx Remapster HD .DAT files." -ForegroundColor Green
    } else {
        Write-Host "Remapster DATs already installed ($RemapExisting files; use -Force to re-download)." -ForegroundColor DarkGray
    }

    # 3. xurion/ffxi-map-dats (wiki-annotated coverage for remaining zones)
    $AnnotExisting = @(Get-ChildItem -Path $AnnotDir -Recurse -Filter '*.DAT' -ErrorAction SilentlyContinue).Count
    if ($Force -or $AnnotExisting -lt 10) {
        $AnnotZip = Join-Path $TempDir 'ffxi-map-dats-master.zip'
        $AnnotUrl = 'https://github.com/xurion/ffxi-map-dats/archive/refs/heads/master.zip'
        Download-File -Url $AnnotUrl -OutFile $AnnotZip -Label 'xurion/ffxi-map-dats (~74 MB)'
        Write-Host "Extracting annotated DATs to $AnnotDir..." -ForegroundColor Cyan
        if ($Force) {
            Remove-Item -Path (Join-Path $AnnotDir '*') -Recurse -Force -ErrorAction SilentlyContinue
        }
        $ExtractTmp = Join-Path $TempDir 'annot_extract'
        if (Test-Path $ExtractTmp) { Remove-Item -Path $ExtractTmp -Recurse -Force }
        Expand-Archive -Path $AnnotZip -DestinationPath $ExtractTmp -Force
        $dats = Get-ChildItem -Path $ExtractTmp -Recurse -File | Where-Object { $_.Extension -match '^\.dat$' }
        $idx = 0
        foreach ($d in $dats) {
            $rel = $d.FullName.Substring($ExtractTmp.Length).TrimStart('\', '/')
            $dst = Join-Path $AnnotDir $rel
            $dstParent = Split-Path -Parent $dst
            if (-not (Test-Path $dstParent)) { New-Item -ItemType Directory -Force -Path $dstParent | Out-Null }
            Move-Item -Path $d.FullName -Destination $dst -Force
            $idx++
        }
        Write-Host "  Installed $idx annotated .DAT files." -ForegroundColor Green
    } else {
        Write-Host "Annotated DATs already installed ($AnnotExisting files; use -Force to re-download)." -ForegroundColor DarkGray
    }
} finally {
    if (Test-Path $TempDir) {
        Remove-Item -Path $TempDir -Recurse -Force -ErrorAction SilentlyContinue
    }
}

# Remove stale map cache so QuetzUI re-indexes with the new packs on next load
$IndexCache = Join-Path $DataDir 'map_index.txt'
if (Test-Path $IndexCache) {
    Remove-Item -Path $IndexCache -Force
    Write-Host "Cleared stale data/map_index.txt cache." -ForegroundColor DarkGray
}

Write-Host ""
Write-Host "Done! Reload QuetzUI in-game (//lua reload QuetzUI) to index and use the new maps." -ForegroundColor Green
