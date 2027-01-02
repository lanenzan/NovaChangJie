<#
.SYNOPSIS
  Builds NovaChangJie for Windows and stages a package in .\dist.

.EXAMPLE
  .\tools\fetch-data.ps1
  .\build.ps1                      # x64 + x86 (32-bit apps need the x86 DLL)
  .\build.ps1 -Arch arm64,x64,x86  # Windows on ARM: native + emulated apps
  .\build.ps1 -Format              # only fix the C++ code style, do not build
  .\build.ps1 -Msi                 # also build dist\NovaChangJie-<ver>-x64.msi

.NOTES
  Needs Visual Studio 2026 or later (any edition) with "Desktop development with C++" and
  a Windows 11 SDK. -Msi also needs the .NET SDK (WiX Toolset 5 is restored
  from NuGet). Building does not install or register anything.
  The build stops if the C++ code does not match .clang-format (braces and new
  lines in all control flow); -Format fixes the code instead of building.
  The version of everything is in the file VERSION. The build also stops if the
  READMEs name the MSI of another version.
#>
[CmdletBinding()]
param(
    [ValidateSet('Release', 'Debug', 'RelWithDebInfo')]
    [string]$Config = 'Release',
    [ValidateSet('x64', 'x86', 'arm64')]
    [string[]]$Arch = @('x64', 'x86'),
    [string]$Dist,
    [switch]$Msi,
    [switch]$Format
)
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $MyInvocation.MyCommand.Path
if (-not $Dist) { $Dist = Join-Path $root 'dist' }
# CMake, the settings app and the MSI read the same file.
$Version = (Get-Content -LiteralPath (Join-Path $root 'VERSION') -Raw).Trim()

# Visual Studio's own CMake first: one on PATH (e.g. Strawberry Perl's) may be
# too old to know the installed Visual Studio.
function Find-CMake {
    $vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
    if (Test-Path $vswhere) {
        $vs = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
        if ($vs) {
            $candidate = Join-Path $vs 'Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe'
            if (Test-Path $candidate) { return $candidate }
        }
    }
    $cmd = Get-Command cmake -ErrorAction SilentlyContinue
    if ($cmd) { return $cmd.Source }
    throw 'CMake not found. Install Visual Studio with C++ CMake tools, or CMake 3.21+.'
}

# clang-format comes with Visual Studio's C++ tools.
function Find-ClangFormat {
    $vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
    if (Test-Path $vswhere) {
        $vs = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
        if ($vs) {
            $candidate = Join-Path $vs 'VC\Tools\Llvm\x64\bin\clang-format.exe'
            if (Test-Path $candidate) { return $candidate }
        }
    }
    $cmd = Get-Command clang-format -ErrorAction SilentlyContinue
    if ($cmd) { return $cmd.Source }
    throw 'clang-format not found. Install Visual Studio with "Desktop development with C++".'
}

# Checks (or with -Fix, corrects) all C++ files against .clang-format.
function Test-CodeStyle([switch]$Fix) {
    $clangFormat = Find-ClangFormat
    $files = @(Get-ChildItem (Join-Path $root 'src'), (Join-Path $root 'tests') -Recurse -File |
        Where-Object { '.cpp', '.h' -contains $_.Extension } | ForEach-Object { $_.FullName })
    $mode = @(if ($Fix) { '-i' } else { '--dry-run', '--Werror' })
    & $clangFormat @mode --style=file $files
    if ($LASTEXITCODE) { throw 'C++ code style check failed. Run .\build.ps1 -Format to fix it.' }
    Write-Host "C++ code style: $($files.Count) files OK"
}

# The READMEs name the MSI file, but cannot read VERSION.
function Test-Version {
    if ($Version -notmatch '^\d+\.\d+\.\d+$') { throw "VERSION must be like 1.2.3, not '$Version'." }
    foreach ($name in 'README.md', 'README.zh-TW.md') {
        $text = Get-Content -LiteralPath (Join-Path $root $name) -Raw -Encoding UTF8
        $found = @([regex]::Matches($text, 'NovaChangJie-([\d.]+)-x64\.msi') | ForEach-Object { $_.Groups[1].Value } | Sort-Object -Unique)
        if ($found.Count -ne 1 -or $found[0] -ne $Version) {
            throw "$name names the MSI of version '$($found -join ', ')', but VERSION is $Version."
        }
    }
}

# CMake remembers which Visual Studio a build directory was configured with and
# fails if that one is gone (e.g. Community replaced by Enterprise). Forget the
# old configuration then, so CMake picks the installed edition. An empty
# instance is a failed or non-Visual Studio configuration: forget that too.
function Reset-StaleCMakeCache([string]$BuildDir) {
    $cache = Join-Path $BuildDir 'CMakeCache.txt'
    if (-not (Test-Path -LiteralPath $cache)) { return }
    $match = Select-String -LiteralPath $cache -Pattern '^CMAKE_GENERATOR_INSTANCE:INTERNAL=([^,]*)' | Select-Object -First 1
    if (-not $match) { return }
    $instance = $match.Matches[0].Groups[1].Value
    if ($instance -and (Test-Path -LiteralPath (Join-Path $instance 'MSBuild'))) { return }
    Write-Host "Visual Studio not found at '$instance': reconfiguring $BuildDir"
    Remove-Item -LiteralPath $cache -Force
    $files = Join-Path $BuildDir 'CMakeFiles'
    if (Test-Path -LiteralPath $files) { Remove-Item -LiteralPath $files -Recurse -Force }
}

# Before anything is deleted or built.
Test-CodeStyle -Fix:$Format
if ($Format) { return }
Test-Version

$cmake = Find-CMake
$platform = @{ x64 = 'x64'; x86 = 'Win32'; arm64 = 'ARM64' }

if (Test-Path $Dist) { Remove-Item $Dist -Recurse -Force }
$first = $true
foreach ($a in $Arch) {
    $buildDir = Join-Path $root "build\$a"
    Reset-StaleCMakeCache $buildDir
    # The first architecture also builds the dictionary.
    $shared = if ($first) { 'ON' } else { 'OFF' }
    & $cmake -S $root -B $buildDir -A $platform[$a] `
        "-DNOVA_INSTALL_SHARED_FILES=$shared" "-DNOVA_BUILD_DICT=$shared"
    if ($LASTEXITCODE) { throw "configure failed ($a)" }
    & $cmake --build $buildDir --config $Config --parallel
    if ($LASTEXITCODE) { throw "build failed ($a)" }
    & $cmake --install $buildDir --config $Config --prefix $Dist
    if ($LASTEXITCODE) { throw "install-to-dist failed ($a)" }
    $first = $false
}

# Settings app (WinUI 3, C++/WinRT; x64). It links the x64 CMake libraries
# built above and carries the Windows App SDK runtime (dist\ui).
if ($Arch -contains 'x64') {
    $vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
    $msbuild = & $vswhere -latest -requires Microsoft.Component.MSBuild -find 'MSBuild\**\Bin\amd64\MSBuild.exe' | Select-Object -First 1
    if (-not $msbuild) { throw 'MSBuild not found.' }
    $uiProject = Join-Path $root 'src\settings-ui\NovaChangJieSettingsUI.vcxproj'
    $uiBuild = Join-Path $root 'build\settings-ui'
    # packages.config restore puts packages in $(SolutionDir)packages.
    & $msbuild $uiProject -t:restore -p:RestorePackagesConfig=true "-p:SolutionDir=$uiBuild\" -v:m -nologo
    if ($LASTEXITCODE) { throw 'settings app: NuGet restore failed' }
    & $msbuild $uiProject -p:Configuration=Release -p:Platform=x64 "-p:NovaLibDir=$root\build\x64\$Config\" -m -v:m -nologo
    if ($LASTEXITCODE) { throw 'settings app: build failed' }
    $uiDist = Join-Path $Dist 'ui'
    New-Item -ItemType Directory -Force -Path $uiDist | Out-Null
    # Only what runs: no debug symbols, import libraries or metadata. WebView2
    # is left out: WinUI needs its package to build, but the app has no web view.
    robocopy (Join-Path $uiBuild 'bin') $uiDist /E /NFL /NDL /NJH /NJS /NP /XF *.pdb *.lib *.exp *.winmd *.ilk Microsoft.Web.WebView2.Core.dll | Out-Null
    if ($LASTEXITCODE -ge 8) { throw 'settings app: staging failed' }
    $global:LASTEXITCODE = 0
    # WinUI's own strings: English (the fallback) and Chinese are enough for
    # a Chinese-only app.
    $keep = 'en-us', 'zh-TW', 'zh-HK', 'zh-CN'
    Get-ChildItem $uiDist -Directory |
        Where-Object { $_.Name -match '^[a-z]{2,3}(-[A-Za-z0-9]+)+$' -and $keep -notcontains $_.Name } |
        Remove-Item -Recurse -Force
    # The licence terms of the Microsoft packages that are built into the
    # settings app or shipped beside it.
    $noticeDir = Join-Path $uiDist 'licenses'
    New-Item -ItemType Directory -Force -Path $noticeDir | Out-Null
    $notices = @{
        'Microsoft.WindowsAppSDK.Runtime.*'            = @{ 'license.txt' = 'WindowsAppSDK-license.txt' }
        'Microsoft.Windows.CppWinRT.*'                 = @{ 'LICENSE' = 'CppWinRT-LICENSE.txt' }
        'Microsoft.Windows.ImplementationLibrary.*'    = @{ 'LICENSE' = 'WIL-LICENSE.txt'; 'ThirdPartyNotices.txt' = 'WIL-ThirdPartyNotices.txt' }
    }
    foreach ($pattern in $notices.Keys) {
        $package = Get-ChildItem (Join-Path $uiBuild 'packages') -Directory -Filter $pattern | Select-Object -First 1
        if (-not $package) { throw "settings app: package $pattern not found" }
        foreach ($name in $notices[$pattern].Keys) {
            $source = Join-Path $package.FullName $name
            if (-not (Test-Path -LiteralPath $source)) { throw "settings app: $source is missing" }
            Copy-Item -LiteralPath $source -Destination (Join-Path $noticeDir $notices[$pattern][$name])
        }
    }
}

if (-not (Test-Path (Join-Path $Dist 'nova.dict'))) {
    Write-Warning 'dist\nova.dict is missing. Run tools\fetch-data.ps1 and build again.'
}
if (-not (Test-Path (Join-Path $Dist 'nova-hanzi.txt'))) {
    Write-Warning 'dist\nova-hanzi.txt is missing (筆劃 and 部首 lookup). Run tools\fetch-data.ps1 and build again.'
}
Write-Host "Package staged in $Dist"

if ($Msi) {
    foreach ($need in 'x64\NovaChangJie.dll', 'x86\NovaChangJie.dll', 'nova.dict', 'nova-hanzi.txt', 'ui\NovaChangJieSettingsUI.exe') {
        if (-not (Test-Path (Join-Path $Dist $need))) { throw "-Msi needs dist\$need (build with -Arch x64,x86 after fetch-data)" }
    }
    $wixproj = Join-Path $root 'installer\msi\NovaChangJie.wixproj'
    $msiOut = Join-Path $root 'build\msi'
    & dotnet build $wixproj --no-incremental -c Release "-p:StageDir=$Dist" -o $msiOut
    if ($LASTEXITCODE) {
        # Compressing the cabinet sometimes fails on a file briefly locked by
        # a sync client or virus scanner; one clean retry gets past it.
        Write-Warning 'MSI build failed; retrying once from a clean state.'
        Remove-Item (Join-Path $root 'installer\msi\obj') -Recurse -Force -ErrorAction SilentlyContinue
        & dotnet build $wixproj --no-incremental -c Release "-p:StageDir=$Dist" -o $msiOut
        if ($LASTEXITCODE) { throw 'MSI build failed' }
    }
    Copy-Item (Join-Path $msiOut "NovaChangJie-$Version-x64.msi") $Dist -Force
    Write-Host "Installer: $(Join-Path $Dist "NovaChangJie-$Version-x64.msi")"
}
Write-Host 'To run the unit tests:  ctest --test-dir build\<arch> -C' $Config
