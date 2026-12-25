<#
.SYNOPSIS
  Downloads the open data NovaChangJie compiles into nova.dict and nova-hanzi.txt.

.DESCRIPTION
  Files are pinned to exact upstream commits and verified by SHA-256, then
  saved to data/sources. Nothing from Microsoft is used.

    table.txt  libcangjie character table (Cangjie 3 + 5 codes, Big5/HKSCS
               flags, simplified forms). Public domain.
    CNS11643-Properties.zip, CNS11643-MapingTables.zip
               CNS11643 全字庫 (stroke counts and radicals for 輸入法整合器).
               政府資料開放授權條款 第1版. Published at a fixed address and updated
               now and then, so a new version is used with a notice.

  -Neural also downloads ONNX Runtime (MIT) to data/onnxruntime, needed to
  build the NovaChangJieLM helper. The training text and the model come from
  tools/prepare-corpus.py and tools/train-lm.py (see README).
#>
[CmdletBinding()]
param(
    [string]$Destination,
    [switch]$Neural
)
$ErrorActionPreference = 'Stop'
$scriptDir = Split-Path -Parent $MyInvocation.MyCommand.Path
if (-not $Destination) { $Destination = Join-Path $scriptDir '..\data\sources' }

$sources = @(
    @{
        Name    = 'table.txt'
        Url     = 'https://gitlab.freedesktop.org/cangjie/libcangjie/-/raw/1f95d1d56ffb328779d46baaab7431fa31349f1e/data/table.txt'
        Sha256  = '86118f2a50591b837e3317a3dab87f96e7188c54046e8ed20dd4a0933877d3ea'
        License = 'Public domain (see libcangjie data/README.table.md)'
        Home    = 'https://gitlab.freedesktop.org/cangjie/libcangjie'
    },
    @{
        Name    = 'CNS11643-Properties.zip'
        Url     = 'https://www.cns11643.gov.tw/opendata/Properties.zip'
        Sha256  = '3d56ef14cc8099893245dac58fe4718d2fa64812b9159352a98a4588ad3efa5c'
        Rolling = $true
        Entries = '^CNS_stroke\.txt$', '^CNS_radical\.txt$', '^CNS_strokes_sequence\.txt$'
        License = '政府資料開放授權條款 第1版 (https://data.gov.tw/license)'
        Home    = 'https://data.gov.tw/dataset/5961'
    },
    @{
        Name    = 'CNS11643-MapingTables.zip'
        Url     = 'https://www.cns11643.gov.tw/opendata/MapingTables.zip'
        Sha256  = '4502fcf7b433d679dee51127298929543ec7f4aa99be93cd219df1552bc3d2bf'
        Rolling = $true
        Entries = , '^Unicode/CNS2UNICODE_'
        License = '政府資料開放授權條款 第1版 (https://data.gov.tw/license)'
        Home    = 'https://data.gov.tw/dataset/5961'
    }
)

Add-Type -AssemblyName System.IO.Compression.FileSystem
# Whether $Path is a zip with a non-empty file for each pattern. A site can answer
# with an error page instead, and a file without fixed versions has no checksum to
# catch that.
function Test-Zip([string]$Path, [string[]]$Entries) {
    try { $archive = [IO.Compression.ZipFile]::OpenRead($Path) } catch { return $false }
    try {
        foreach ($pattern in $Entries) {
            if (-not ($archive.Entries | Where-Object { $_.FullName -match $pattern -and $_.Length })) { return $false }
        }
        return $true
    } catch { return $false } finally { $archive.Dispose() }
}

New-Item -ItemType Directory -Force -Path $Destination | Out-Null
$Destination = (Resolve-Path $Destination).Path

$notes = @('# NovaChangJie data sources', '', 'nova.dict is compiled from table.txt, nova-hanzi.txt from table.txt and CNS11643:', '')
foreach ($s in $sources) {
    $target = Join-Path $Destination $s.Name
    # A file without fixed versions is kept once it is there and usable; delete it to update.
    $ok = (Test-Path $target) -and $(
        if ($s.Rolling) { Test-Zip $target $s.Entries }
        else { (Get-FileHash $target -Algorithm SHA256).Hash -eq $s.Sha256 })
    if (-not $ok) {
        Write-Host "Downloading $($s.Name) ..."
        $tmp = "$target.download"
        # curl.exe ships with Windows 10+. Some hosts answer PowerShell's own
        # web client with a bot-check page; the checksum below catches that.
        $curl = Get-Command curl.exe -ErrorAction SilentlyContinue
        if ($curl) {
            & $curl.Source -fsSL --retry 3 -o $tmp $s.Url
            if ($LASTEXITCODE) { throw "Download failed for $($s.Name) (curl exit code $LASTEXITCODE)" }
        } else {
            Invoke-WebRequest -Uri $s.Url -OutFile $tmp -UseBasicParsing -UserAgent 'curl/8.0'
        }
        $hash = (Get-FileHash $tmp -Algorithm SHA256).Hash
        if ($s.Rolling -and -not (Test-Zip $tmp $s.Entries)) {
            Remove-Item $tmp -Force
            throw "The download of $($s.Name) is not the expected zip file (perhaps an error page). Try again later."
        }
        if ($hash -ne $s.Sha256 -and $s.Rolling) {
            Write-Warning "$($s.Name) is a different version than the one tested with ($hash)."
        } elseif ($hash -ne $s.Sha256) {
            Remove-Item $tmp -Force
            throw "Checksum mismatch for $($s.Name): expected $($s.Sha256), got $hash"
        }
        Move-Item $tmp $target -Force
    } else {
        Write-Host "$($s.Name) is up to date."
    }
    $notes += "- **$($s.Name)** - $($s.Home)"
    $notes += "  - URL: $($s.Url)"
    $notes += "  - SHA-256: ``$((Get-FileHash $target -Algorithm SHA256).Hash.ToLowerInvariant())``"
    $notes += "  - License: $($s.License)"
}
$notes += ''
$notes += 'If you redistribute nova.dict or nova-hanzi.txt, include this file and comply with the licenses above.'
$notes += '', '## CNS11643 全字庫', '',
    '提供機關：數位發展部。資料：CNS11643中文標準交換碼全字庫 (屬性資料、中文碼對照表)。',
    '此開放資料依政府資料開放授權條款 (Open Government Data License) 進行公眾釋出，使用者於遵守本條款各項規定之前提下，得利用之。',
    '政府資料開放授權條款：https://data.gov.tw/license',
    'nova-hanzi.txt 由上述資料改作 (擷取筆畫數與部首，並推算部首外筆畫)。'
Set-Content -Path (Join-Path $Destination 'SOURCES.md') -Value $notes -Encoding UTF8

# nova-hanzi.txt, for 筆劃 and 部首 lookup. Tab separated:
#   R  radical number  the radical  its strokes
#   C  character  total strokes  radical number  strokes besides the radical  set (0 Big5, 1 HKSCS, 2 other)
# Only characters in table.txt are listed.
Write-Host 'Writing nova-hanzi.txt ...'
# Tab separated lines of the zip's entries matching $Pattern, as arrays.
function Read-CnsRows([string]$Zip, [string]$Pattern) {
    $archive = [IO.Compression.ZipFile]::OpenRead((Join-Path $Destination $Zip))
    try {
        $rows = New-Object Collections.Generic.List[string[]]
        foreach ($entry in $archive.Entries) {
            if ($entry.FullName -notmatch $Pattern) { continue }
            $reader = New-Object IO.StreamReader ($entry.Open(), [Text.Encoding]::UTF8)
            while ($null -ne ($line = $reader.ReadLine())) {
                $f = $line.Split("`t")
                if ($f.Count -ge 2) { $rows.Add($f) }
            }
            $reader.Dispose()
        }
        if (-not $rows.Count) { throw "$Zip has no $Pattern" }
        return , $rows
    } finally { $archive.Dispose() }
}
# CNS code -> character, then each property by character.
$unicode = @{}
foreach ($f in (Read-CnsRows 'CNS11643-MapingTables.zip' '^Unicode/CNS2UNICODE_')) {
    $cp = 0
    if ([int]::TryParse($f[1].Trim(), 'HexNumber', $null, [ref]$cp) -and $cp -ge 0x2E80 -and ($cp -lt 0xD800 -or $cp -gt 0xDFFF)) {
        $unicode[$f[0]] = [char]::ConvertFromUtf32($cp)
    }
}
function Read-CnsProperty([string]$Name) {
    $map = New-Object 'Collections.Generic.Dictionary[string,string]' ([StringComparer]::Ordinal)
    foreach ($f in (Read-CnsRows 'CNS11643-Properties.zip' "^$Name$")) {
        $c = $unicode[$f[0]]
        if ($c -and -not $map.ContainsKey($c)) { $map[$c] = $f[1].Trim() }
    }
    return $map
}
$strokes = Read-CnsProperty 'CNS_stroke.txt'
$radicalOf = Read-CnsProperty 'CNS_radical.txt'
$order = Read-CnsProperty 'CNS_strokes_sequence.txt'  # One digit (1-5) per stroke.
# Radicals whose form inside a character has fewer strokes than on its own.
# The first group stands on the left or top, so the stroke order starts with it.
$leading = @{ 61 = '忄'; 64 = '扌'; 85 = '氵'; 94 = '犭'; 96 = '王'; 140 = '艹' }
$short = @{ 122 = '罒'; 125 = '耂'; 130 = '月'; 162 = '辶'; 163 = '阝'; 170 = '阝'; 184 = '飠' }
$radicalText = @{}
foreach ($n in 1..214) {
    # The Kangxi Radicals block, as ordinary characters.
    $radicalText[$n] = ([string][char](0x2EFF + $n)).Normalize([Text.NormalizationForm]::FormKC)
}
function Get-RadicalStrokes([string]$Character, [int]$Radical) {
    $full = $radicalText[$Radical]
    $form = $full
    $o = $order[$Character]
    if ($o -and $Character -cne $full) {
        if ($leading[$Radical]) {
            if ($o.StartsWith($order[$leading[$Radical]])) { $form = $leading[$Radical] }
            elseif ($Radical -eq 85 -and $o.EndsWith($order['氺'])) { $form = '氺' }
        } elseif ($short[$Radical] -and -not $o.Contains($order[$full])) { $form = $short[$Radical] }
    }
    return [int]$strokes[$form]
}
$hanzi = New-Object Collections.Generic.List[string]
foreach ($n in 1..214) { $hanzi.Add("R`t$n`t$($radicalText[$n])`t$($strokes[$radicalText[$n]])") }
$seen = New-Object 'Collections.Generic.HashSet[string]' ([StringComparer]::Ordinal)
foreach ($line in [IO.File]::ReadLines((Join-Path $Destination 'table.txt'))) {
    if ($line.StartsWith('#')) { continue }
    $f = $line.Split(' ')
    if ($f.Count -lt 5 -or -not $f[0]) { continue }
    # Compatibility ideographs look the same as the character they stand for.
    if (-not $f[0].IsNormalized()) { continue }
    if (-not $seen.Add($f[0])) { continue }  # One line per code: list the character once.
    $total = $strokes[$f[0]]
    $radical = $radicalOf[$f[0]]
    if (-not $total -or -not $radical) { continue }
    $rest = [Math]::Max(0, [int]$total - (Get-RadicalStrokes $f[0] $radical))
    $set = if ($f[3] -eq '1') { 0 } elseif ($f[4] -eq '1') { 1 } else { 2 }
    $hanzi.Add("C`t$($f[0])`t$total`t$radical`t$rest`t$set")
}
[IO.File]::WriteAllLines((Join-Path $Destination 'nova-hanzi.txt'), $hanzi)
Write-Host "Data ready in $Destination"

if ($Neural) {
    $ort = @{
        Name   = 'onnxruntime-win-x64-1.30.0'
        Url    = 'https://github.com/microsoft/onnxruntime/releases/download/v1.30.0/onnxruntime-win-x64-1.30.0.zip'
        Sha256 = 'c6ba983baf5681af108599675d2a89c2d145512d02de28aed0bff177cd0ba949'
    }
    $ortRoot = Join-Path $scriptDir '..\data\onnxruntime'
    New-Item -ItemType Directory -Force -Path $ortRoot | Out-Null
    $ortRoot = (Resolve-Path $ortRoot).Path
    if (Test-Path (Join-Path $ortRoot "$($ort.Name)\include\onnxruntime_cxx_api.h")) {
        Write-Host "$($ort.Name) is up to date."
    } else {
        $zip = Join-Path $ortRoot "$($ort.Name).zip"
        if (-not ((Test-Path $zip) -and ((Get-FileHash $zip -Algorithm SHA256).Hash -eq $ort.Sha256))) {
            Write-Host "Downloading $($ort.Name) ..."
            & curl.exe -fsSL --retry 3 -o $zip $ort.Url
            if ($LASTEXITCODE) { throw "Download failed for $($ort.Name)" }
            if ((Get-FileHash $zip -Algorithm SHA256).Hash -ne $ort.Sha256) {
                Remove-Item $zip -Force
                throw "Checksum mismatch for $($ort.Name)"
            }
        }
        Expand-Archive -Path $zip -DestinationPath $ortRoot -Force
        # Debug symbols are not needed (and are 420 MB).
        Get-ChildItem (Join-Path $ortRoot $ort.Name) -Recurse -Filter *.pdb | Remove-Item -Force
    }
    Write-Host "ONNX Runtime ready in $ortRoot"
}
