param(
    [ValidateSet('Debug', 'Release')][string]$Configuration = 'Release',
    [switch]$Test
)

$ErrorActionPreference = 'Stop'
$vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
if (-not (Test-Path -LiteralPath $vswhere)) {
    throw 'Install Visual Studio 2022 Build Tools with Desktop development with C++.'
}
$installation = & $vswhere -latest -products '*' -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
if (-not $installation) { throw 'The Visual C++ x64 build tools are required.' }
$msbuild = Join-Path $installation 'MSBuild\Current\Bin\MSBuild.exe'
& $msbuild (Join-Path $PSScriptRoot 'WPlayer.Native.vcxproj') /m /nologo /verbosity:minimal `
    "/p:Configuration=$Configuration" /p:Platform=x64 "/p:WPlayerNativeTests=$($Test.IsPresent.ToString().ToLowerInvariant())"
if ($LASTEXITCODE -ne 0) { throw 'Native audio engine build failed.' }
if ($Test) {
    & (Join-Path $PSScriptRoot "bin\x64\$Configuration\Tests\wplayer_native_tests.exe")
    if ($LASTEXITCODE -ne 0) { throw 'Native decode-ahead tests failed.' }
}
