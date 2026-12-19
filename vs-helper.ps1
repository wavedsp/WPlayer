# Dot-sourced by build.ps1 and get-dependencies.ps1. Finds Visual Studio, its CMake,
# the CMake generator for that Visual Studio ("Visual Studio 17 2022", ...) and the
# newest installed MSVC that can compile for a given architecture, so the build keeps
# working when Visual Studio or MSVC is updated or an old side-by-side MSVC remains.
$vswhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
$vsInfo = if (Test-Path -LiteralPath $vswhere) {
    & $vswhere -latest -products '*' -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -format json | ConvertFrom-Json
}
if (-not $vsInfo) { throw 'Visual Studio with the C++ desktop workload (MSVC x64) is required.' }
$vs = $vsInfo[0].installationPath
$cmake = Join-Path $vs 'Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe'
if (-not (Test-Path -LiteralPath $cmake)) { $cmake = (Get-Command cmake -ErrorAction Stop).Source }
# Taken from CMake's own generator list: catalog.productLineVersion is "18", not
# "2026", on Visual Studio 2026, so it cannot be used to build the name.
$vsMajor = ([version]$vsInfo[0].installationVersion).Major
$generator = (& $cmake -E capabilities | ConvertFrom-Json).generators.name |
    Where-Object { $_ -match "^Visual Studio $vsMajor \d{4}$" } | Select-Object -First 1
if (-not $generator) { throw "$cmake has no generator for Visual Studio $vsMajor; install a newer CMake." }

# The newest MSVC version with a compiler for $Architecture (x64 or ARM64), or nothing.
# MSBuild otherwise takes the version named by VC\Auxiliary\Build's default files,
# which can point at an older side-by-side MSVC that lacks that compiler.
function Find-Msvc([string]$Architecture) {
    Get-ChildItem (Join-Path $vs 'VC\Tools\MSVC') -Directory |
        Where-Object { Test-Path (Join-Path $_.FullName "bin\Host*\$($Architecture.ToLowerInvariant())\cl.exe") } |
        Sort-Object { [version]$_.Name } -Descending | Select-Object -First 1 -ExpandProperty Name
}

# Runs $Script with MSBuild pinned to MSVC $Msvc (MSBuild reads VCToolsVersion from the environment).
function Invoke-WithMsvc([string]$Msvc, [scriptblock]$Script) {
    $previous = $env:VCToolsVersion
    $env:VCToolsVersion = $Msvc
    try { & $Script } finally { $env:VCToolsVersion = $previous }
}

# A CMake build folder made by another Visual Studio or MSVC version cannot be
# reconfigured in place (CMake keeps the compiler it found), so start it again.
# $Stamp records what the folder was configured with.
function Reset-BuildFolder([string]$Folder, [string]$Stamp, [string]$Toolset) {
    if ((Test-Path -LiteralPath $Folder) -and -not ((Test-Path -LiteralPath $Stamp) -and (Get-Content -LiteralPath $Stamp -Raw).Trim() -eq $Toolset)) {
        Write-Host "Reconfiguring $Folder from scratch for $Toolset."
        Remove-Item -LiteralPath $Folder -Recurse -Force
    }
}
