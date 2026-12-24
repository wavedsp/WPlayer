param(
    [ValidateSet('x64', 'ARM64')]
    [string]$Architecture = 'x64'
)
# Provides the TagLib and utfcpp sources and builds tag.dll into the git-ignored
# native\taglib folder (native\arm64\taglib for -Architecture ARM64). Each archive
# comes from the download cache, the WAVEDSP_DEPS_MIRROR folder or its pinned URL
# (all checked against the SHA-256 in native-dependencies.json). If a pinned archive
# has disappeared upstream, the newest version is used with a warning, and if nothing
# works the script stops with an error saying what to do (download-helper.ps1). A
# stamp file keeps later builds from rebuilding an unchanged TagLib.
$ErrorActionPreference = 'Stop'
$ProgressPreference = 'SilentlyContinue'
$lockFile = Join-Path $PSScriptRoot 'native-dependencies.json'
$lock = Get-Content -LiteralPath $lockFile -Raw | ConvertFrom-Json
$native = Join-Path $PSScriptRoot $(if ($Architecture -eq 'x64') { 'native' } else { 'native\arm64' })
$cache = Join-Path $PSScriptRoot 'artifacts\downloads'
$install = Join-Path $native 'taglib'
. (Join-Path $PSScriptRoot 'download-helper.ps1')

Write-Host 'Checking cached TagLib and utfcpp dependencies...'
$taglib = Get-Dependency -Name 'taglib' -Entry $lock.taglib -LockFile $lockFile -Cache $cache -FileName { param($v) "taglib-$v.tar.gz" } -Latest {
    Get-GitHubReleaseAsset 'taglib/taglib' '^taglib-[\d.]+\.tar\.gz$'
}
$utfcpp = Get-Dependency -Name 'utfcpp' -Entry $lock.utfcpp -LockFile $lockFile -Cache $cache -FileName { param($v) "utfcpp-$v.tar.gz" } -Latest {
    # utfcpp releases carry no assets; GitHub's tag archive is the source.
    $release = Invoke-GitHubApi 'repos/nemtrif/utfcpp/releases/latest'
    [pscustomobject]@{
        Version = $release.tag_name -replace '^v', ''
        Url     = "https://github.com/nemtrif/utfcpp/archive/refs/tags/$($release.tag_name).tar.gz"
    }
}

$stampText = "taglib $($taglib.Version) $($taglib.Sha256); utfcpp $($utfcpp.Version) $($utfcpp.Sha256); $Architecture"
$stamp = Join-Path $install 'dependency.stamp'
if ((Test-Path -LiteralPath (Join-Path $install 'bin\tag.dll')) -and (Test-Path -LiteralPath $stamp) -and
    ((Get-Content -LiteralPath $stamp -Raw).Trim() -eq $stampText)) {
    Write-Output "TagLib $($taglib.Version) ($Architecture) is ready."
    return
}

. (Join-Path $PSScriptRoot 'vs-helper.ps1')
$msvc = Find-Msvc $Architecture
if (-not $msvc) { throw "No MSVC $Architecture compiler is installed; add it in the Visual Studio Installer." }

$stage = Join-Path $PSScriptRoot ('artifacts\taglib-' + [guid]::NewGuid().ToString('N'))
$previousTools = $env:VCToolsVersion
$env:VCToolsVersion = $msvc
try {
    Write-Host "Preparing TagLib $($taglib.Version) ($Architecture)..."
    [IO.Directory]::CreateDirectory($stage) | Out-Null
    # Windows' bsdtar unpacks .tar.gz without extra tools. Use its full path: Git's tar, if first on PATH, reads C: as a remote host.
    & "$env:SystemRoot\System32\tar.exe" -xzf $taglib.Path -C $stage
    if ($LASTEXITCODE -ne 0) { throw "TagLib $($taglib.Version) extraction failed." }
    & "$env:SystemRoot\System32\tar.exe" -xzf $utfcpp.Path -C $stage
    if ($LASTEXITCODE -ne 0) { throw "utfcpp $($utfcpp.Version) extraction failed." }
    $source = Get-ChildItem -LiteralPath $stage -Directory -Filter 'taglib-*' | Select-Object -First 1 -ExpandProperty FullName
    $utfcppRoot = Get-ChildItem -LiteralPath $stage -Directory -Filter 'utfcpp-*' | Select-Object -First 1 -ExpandProperty FullName
    if (-not $source -or -not $utfcppRoot) { throw 'The TagLib or utfcpp archive did not have the expected top-level folder.' }
    $utfcppSource = Join-Path $utfcppRoot 'source'
    $build = Join-Path $stage 'build'
    if (Test-Path -LiteralPath $install) { Remove-Item -LiteralPath $install -Recurse -Force }
    # The pinned utfcpp is used instead of the copy TagLib bundles. The static CRT
    # keeps tag.dll free of the Visual C++ redistributable, like wplayer.exe;
    # TagLib's ENABLE_STATIC_RUNTIME flag rewrite is ignored by CMake 3.15+.
    Write-Host 'Configuring TagLib...'
    & $cmake -S $source -B $build -G $generator -A $Architecture "-DCMAKE_GENERATOR_INSTANCE=$vs" `
        -DBUILD_SHARED_LIBS=ON -DCMAKE_MSVC_RUNTIME_LIBRARY=MultiThreaded -DWITH_ZLIB=OFF `
        -DBUILD_TESTING=OFF -DBUILD_EXAMPLES=OFF -DBUILD_BINDINGS=OFF `
        "-Dutf8cpp_INCLUDE_DIR=$utfcppSource" "-DCMAKE_INSTALL_PREFIX=$install"
    if ($LASTEXITCODE -ne 0) { throw "TagLib $($taglib.Version) configuration failed." }
    Write-Host 'Building TagLib (this can take a few minutes)...'
    & $cmake --build $build --config Release --parallel -- /nologo /v:minimal
    if ($LASTEXITCODE -ne 0) { throw "TagLib $($taglib.Version) build failed." }
    Write-Host 'Installing TagLib...'
    & $cmake --install $build --config Release
    if ($LASTEXITCODE -ne 0) { throw "TagLib $($taglib.Version) install failed." }
    foreach ($name in @('bin\tag.dll', 'lib\tag.lib', 'include\taglib\fileref.h')) {
        if (-not (Test-Path -LiteralPath (Join-Path $install $name))) { throw "TagLib install is incomplete: $name" }
    }
    [IO.File]::WriteAllText($stamp, $stampText)
}
finally {
    $env:VCToolsVersion = $previousTools
    if (Test-Path -LiteralPath $stage) { Remove-Item -LiteralPath $stage -Recurse -Force }
}
$note = if ($taglib.Pinned -and $utfcpp.Pinned) { 'Verified and built' } else { 'Built (not all pinned, see the warnings above)' }
Write-Output "$note TagLib $($taglib.Version) (tag.dll, $Architecture)."
