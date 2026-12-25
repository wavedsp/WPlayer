param(
    [ValidateSet('Debug', 'Release')]
    [string]$Configuration = 'Release',
    [switch]$Test,
    [switch]$Publish,
    [switch]$Portable,
    [switch]$NoArm64
)

# Builds the native WPlayer 2.0 with CMake and MSVC: x64 into out\ and, when the MSVC
# ARM64 build tools are installed, ARM64 (Windows on ARM PCs) into out-arm64\. -Test
# runs the native ctest suites (x64 only; ARM64 tests cannot run on an x64 PC);
# -Publish (or its alias -Portable) stages the x64 app in bin\ and the ARM64 app in bin-arm64\.
# The Total Commander Lister plugin (WPlayer_wlx.zip) is x64 only and goes to bin\.
$ErrorActionPreference = 'Stop'
if ($Portable) { $Publish = $true }
. (Join-Path $PSScriptRoot 'vs-helper.ps1')

# Configures and builds one architecture into $Folder against the TagLib in $Native.
function Build-WPlayer([string]$Architecture, [string]$Folder, [string]$Native, [string[]]$Options) {
    $msvc = Find-Msvc $Architecture
    $toolset = "$generator, MSVC $msvc"
    $stamp = Join-Path $Folder 'wplayer-toolset.txt'
    Reset-BuildFolder $Folder $stamp $toolset
    Invoke-WithMsvc $msvc {
        Write-Host "Configuring WPlayer $Architecture ($toolset)..."
        & $cmake -S $PSScriptRoot -B $Folder -G $generator -A $Architecture "-DCMAKE_GENERATOR_INSTANCE=$vs" "-DWPLAYER_NATIVE:PATH=$Native" @Options
        if ($LASTEXITCODE -ne 0) { throw "WPlayer $Architecture CMake configuration failed." }
        Set-Content -LiteralPath $stamp $toolset
        Write-Host "Building WPlayer $Architecture ($Configuration)..."
        & $cmake --build $Folder --config $Configuration --parallel -- /nologo /v:minimal
        if ($LASTEXITCODE -ne 0) { throw "WPlayer $Architecture build failed." }
    }
}

# Stages the app built in $Folder, with the tag.dll from $Native, in $Destination.
function Publish-WPlayer([string]$Folder, [string]$Native, [string]$Destination) {
    # Leftovers of a 1.x publish (wplayer.dll, TagLibSharp, a .NET runtime) must not survive next to the native app.
    if (Test-Path -LiteralPath $Destination) { Remove-Item -LiteralPath $Destination -Recurse -Force }
    [IO.Directory]::CreateDirectory($Destination) | Out-Null
    Copy-Item -LiteralPath (Join-Path $Folder "$Configuration\wplayer.exe") -Destination $Destination
    Copy-Item -LiteralPath (Join-Path $Native 'taglib\bin\tag.dll') -Destination $Destination
    Copy-Item -LiteralPath (Join-Path $PSScriptRoot 'src\Win32\wplayer.ico') -Destination $Destination
    Copy-Item -LiteralPath (Join-Path $PSScriptRoot 'LICENSE') -Destination $Destination
    $licenses = Join-Path $Destination 'licenses'
    [IO.Directory]::CreateDirectory($licenses) | Out-Null
    Get-ChildItem -LiteralPath (Join-Path $PSScriptRoot 'licenses') -File | ForEach-Object {
        Copy-Item -LiteralPath $_.FullName -Destination $licenses
    }
    Copy-Item -LiteralPath (Join-Path $PSScriptRoot 'native-dependencies.json') -Destination $licenses
    foreach ($name in @('wplayer.exe','tag.dll','wplayer.ico','LICENSE','licenses\TagLib-LGPL-2.1.txt','licenses\TagLib-NOTICE.txt')) {
        if (-not (Test-Path -LiteralPath (Join-Path $Destination $name))) { throw "Publish is incomplete: $name" }
    }
    $managed = @(Get-ChildItem -LiteralPath $Destination -Recurse -File | Where-Object {
        $_.Name -like '*.runtimeconfig.json' -or $_.Name -like '*.deps.json' -or $_.Name -in @('coreclr.dll','hostfxr.dll','wplayer.dll','TagLibSharp.dll')
    })
    if ($managed.Count) { throw "Publish contains .NET files: $($managed.Name -join ', ')" }
}

if (-not (Find-Msvc x64)) { throw 'No MSVC x64 compiler found; repair the Visual Studio C++ workload.' }
Write-Host 'Checking native dependencies...'
& (Join-Path $PSScriptRoot 'get-dependencies.ps1') -Architecture x64
$build = Join-Path $PSScriptRoot 'out'
$native = Join-Path $PSScriptRoot 'native'
Build-WPlayer x64 $build $native @()

if ($Test) {
    $ctest = Join-Path (Split-Path $cmake) 'ctest.exe'
    if (-not (Test-Path -LiteralPath $ctest)) { $ctest = (Get-Command ctest -ErrorAction Stop).Source }
    & $ctest --test-dir $build -C $Configuration --output-on-failure
    if ($LASTEXITCODE -ne 0) { throw 'WPlayer native tests failed.' }
}

$arm64Build = Join-Path $PSScriptRoot 'out-arm64'
$arm64Native = Join-Path $native 'arm64'
$arm64 = $false
if (-not $NoArm64) {
    if (Find-Msvc ARM64) {
        & (Join-Path $PSScriptRoot 'get-dependencies.ps1') -Architecture ARM64
        Build-WPlayer ARM64 $arm64Build $arm64Native @('-DBUILD_TESTING=OFF')
        $arm64 = $true
    } else {
        Write-Warning 'Skipping the ARM64 build: add "MSVC C++ ARM64/ARM64EC build tools (Latest)" (Microsoft.VisualStudio.Component.VC.Tools.ARM64) in the Visual Studio Installer, or pass -NoArm64.'
    }
}

if ($Publish) {
    $destination = Join-Path $PSScriptRoot 'bin'
    Publish-WPlayer $build $native $destination
    # The zip is complete by itself: Total Commander installs the plugin from it.
    Copy-Item -LiteralPath (Join-Path $build "$Configuration\WPlayer_wlx.zip") -Destination $destination
    $version = (Get-Item -LiteralPath (Join-Path $destination 'wplayer.exe')).VersionInfo.ProductVersion
    Write-Output "Native WPlayer $version (no .NET runtime required): $(Join-Path $destination 'wplayer.exe')"
    Write-Output "Total Commander Lister plugin: $(Join-Path $destination 'WPlayer_wlx.zip')"
    if ($arm64) {
        $arm64Destination = Join-Path $PSScriptRoot 'bin-arm64'
        Publish-WPlayer $arm64Build $arm64Native $arm64Destination
        Write-Output "Native WPlayer $version ARM64: $(Join-Path $arm64Destination 'wplayer.exe')"
    }
} else {
    Write-Output "WPlayer x64: $(Join-Path $build "$Configuration\wplayer.exe")"
    if ($arm64) { Write-Output "WPlayer ARM64: $(Join-Path $arm64Build "$Configuration\wplayer.exe")" }
}