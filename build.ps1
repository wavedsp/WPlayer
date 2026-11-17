param(
    [ValidateSet('Debug', 'Release')]
    [string]$Configuration = 'Release',
    [switch]$Test,
    [switch]$Publish,
    [switch]$Portable
)

# Builds the native WPlayer 2.0 with CMake and MSVC. -Test runs the native
# ctest suites; -Publish (or its alias -Portable) stages the app in bin\.
$ErrorActionPreference = 'Stop'
if ($Portable) { $Publish = $true }
Write-Host 'Checking native dependencies...'
& (Join-Path $PSScriptRoot 'get-dependencies.ps1')
$vswhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
$vs = if (Test-Path -LiteralPath $vswhere) {
    & $vswhere -latest -products '*' -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
}
if (-not $vs) { throw 'Visual Studio with the C++ desktop workload (MSVC x64) is required.' }
$cmake = Join-Path $vs 'Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe'
if (-not (Test-Path -LiteralPath $cmake)) { $cmake = (Get-Command cmake -ErrorAction Stop).Source }
$build = Join-Path $PSScriptRoot 'out'
Write-Host 'Configuring WPlayer...'
& $cmake -S $PSScriptRoot -B $build -G 'Visual Studio 17 2022' -A x64
if ($LASTEXITCODE -ne 0) { throw 'CMake configuration failed.' }
Write-Host "Building WPlayer ($Configuration)..."
& $cmake --build $build --config $Configuration --parallel -- /nologo /v:minimal
if ($LASTEXITCODE -ne 0) { throw 'WPlayer build failed.' }

if ($Test) {
    $ctest = Join-Path (Split-Path $cmake) 'ctest.exe'
    if (-not (Test-Path -LiteralPath $ctest)) { $ctest = (Get-Command ctest -ErrorAction Stop).Source }
    & $ctest --test-dir $build -C $Configuration --output-on-failure
    if ($LASTEXITCODE -ne 0) { throw 'WPlayer native tests failed.' }
}

if ($Publish) {
    $destination = Join-Path $PSScriptRoot 'bin'
    # Leftovers of a 1.x publish (wplayer.dll, TagLibSharp, a .NET runtime) must not survive next to the native app.
    if (Test-Path -LiteralPath $destination) { Remove-Item -LiteralPath $destination -Recurse -Force }
    [IO.Directory]::CreateDirectory($destination) | Out-Null
    Copy-Item -LiteralPath (Join-Path $build "$Configuration\wplayer.exe") -Destination $destination
    Copy-Item -LiteralPath (Join-Path $PSScriptRoot 'native\taglib\bin\tag.dll') -Destination $destination
    Copy-Item -LiteralPath (Join-Path $PSScriptRoot 'src\Win32\wplayer.ico') -Destination $destination
    Copy-Item -LiteralPath (Join-Path $PSScriptRoot 'LICENSE') -Destination $destination
    $licenses = Join-Path $destination 'licenses'
    [IO.Directory]::CreateDirectory($licenses) | Out-Null
    Get-ChildItem -LiteralPath (Join-Path $PSScriptRoot 'licenses') -File | ForEach-Object {
        Copy-Item -LiteralPath $_.FullName -Destination $licenses
    }
    Copy-Item -LiteralPath (Join-Path $PSScriptRoot 'native-dependencies.json') -Destination $licenses
    foreach ($name in @('wplayer.exe','tag.dll','wplayer.ico','LICENSE','licenses\TagLib-LGPL-2.1.txt','licenses\TagLib-NOTICE.txt')) {
        if (-not (Test-Path -LiteralPath (Join-Path $destination $name))) { throw "Publish is incomplete: $name" }
    }
    $managed = @(Get-ChildItem -LiteralPath $destination -Recurse -File | Where-Object {
        $_.Name -like '*.runtimeconfig.json' -or $_.Name -like '*.deps.json' -or $_.Name -in @('coreclr.dll','hostfxr.dll','wplayer.dll','TagLibSharp.dll')
    })
    if ($managed.Count) { throw "Publish contains .NET files: $($managed.Name -join ', ')" }
    $version = (Get-Item -LiteralPath (Join-Path $destination 'wplayer.exe')).VersionInfo.ProductVersion
    Write-Output "Native WPlayer $version (no .NET runtime required): $(Join-Path $destination 'wplayer.exe')"
}