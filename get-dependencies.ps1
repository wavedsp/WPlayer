param()
# Downloads the pinned TagLib and utfcpp sources, verifies their SHA-256 and
# builds tag.dll into the git-ignored native\taglib folder. A stamp file keeps
# later builds from rebuilding an unchanged TagLib.
$ErrorActionPreference = 'Stop'
$ProgressPreference = 'SilentlyContinue'
$lock = Get-Content -LiteralPath (Join-Path $PSScriptRoot 'native-dependencies.json') -Raw | ConvertFrom-Json
$native = Join-Path $PSScriptRoot 'native'
$cache = Join-Path $PSScriptRoot 'artifacts\downloads'
$install = Join-Path $native 'taglib'
$stampText = "taglib $($lock.taglib.version) $($lock.taglib.sha256); utfcpp $($lock.utfcpp.version) $($lock.utfcpp.sha256)"
$stamp = Join-Path $install 'dependency.stamp'
if ((Test-Path -LiteralPath (Join-Path $install 'bin\tag.dll')) -and (Test-Path -LiteralPath $stamp) -and
    ((Get-Content -LiteralPath $stamp -Raw).Trim() -eq $stampText)) {
    Write-Output "TagLib $($lock.taglib.version) is ready."
    return
}

function Get-Verified([string]$Name, $Entry) {
    $archive = Join-Path $cache $Name
    if (-not (Test-Path -LiteralPath $archive)) {
        Invoke-WebRequest $Entry.url -OutFile $archive -TimeoutSec 180
    }
    if ((Get-FileHash -LiteralPath $archive -Algorithm SHA256).Hash -ne $Entry.sha256) {
        throw "Hash mismatch. Remove the corrupt download and retry: $archive"
    }
    $archive
}

[IO.Directory]::CreateDirectory($cache) | Out-Null
$taglibArchive = Get-Verified "taglib-$($lock.taglib.version).tar.gz" $lock.taglib
$utfcppArchive = Get-Verified "utfcpp-$($lock.utfcpp.version).tar.gz" $lock.utfcpp

$vswhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
$vs = if (Test-Path -LiteralPath $vswhere) {
    & $vswhere -latest -products '*' -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
}
if (-not $vs) { throw 'Visual Studio with the C++ desktop workload (MSVC x64) is required.' }
$cmake = Join-Path $vs 'Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe'
if (-not (Test-Path -LiteralPath $cmake)) { $cmake = (Get-Command cmake -ErrorAction Stop).Source }

$stage = Join-Path $PSScriptRoot ('artifacts\taglib-' + [guid]::NewGuid().ToString('N'))
try {
    [IO.Directory]::CreateDirectory($stage) | Out-Null
    # Windows' bsdtar unpacks .tar.gz without extra tools.
    & tar.exe -xzf $taglibArchive -C $stage
    if ($LASTEXITCODE -ne 0) { throw 'TagLib extraction failed.' }
    & tar.exe -xzf $utfcppArchive -C $stage
    if ($LASTEXITCODE -ne 0) { throw 'utfcpp extraction failed.' }
    $source = Join-Path $stage "taglib-$($lock.taglib.version)"
    $utfcpp = Join-Path $stage "utfcpp-$($lock.utfcpp.version)\source"
    $build = Join-Path $stage 'build'
    if (Test-Path -LiteralPath $install) { Remove-Item -LiteralPath $install -Recurse -Force }
    # The pinned utfcpp is used instead of the copy TagLib bundles. The static CRT
    # keeps tag.dll free of the Visual C++ redistributable, like wplayer.exe;
    # TagLib's ENABLE_STATIC_RUNTIME flag rewrite is ignored by CMake 3.15+.
    & $cmake -S $source -B $build -G 'Visual Studio 17 2022' -A x64 `
        -DBUILD_SHARED_LIBS=ON -DCMAKE_MSVC_RUNTIME_LIBRARY=MultiThreaded -DWITH_ZLIB=OFF `
        -DBUILD_TESTING=OFF -DBUILD_EXAMPLES=OFF -DBUILD_BINDINGS=OFF `
        "-Dutf8cpp_INCLUDE_DIR=$utfcpp" "-DCMAKE_INSTALL_PREFIX=$install" | Out-Null
    if ($LASTEXITCODE -ne 0) { throw 'TagLib configuration failed.' }
    & $cmake --build $build --config Release --parallel -- /nologo /v:quiet | Out-Host
    if ($LASTEXITCODE -ne 0) { throw 'TagLib build failed.' }
    & $cmake --install $build --config Release | Out-Null
    if ($LASTEXITCODE -ne 0) { throw 'TagLib install failed.' }
    foreach ($name in @('bin\tag.dll', 'lib\tag.lib', 'include\taglib\fileref.h')) {
        if (-not (Test-Path -LiteralPath (Join-Path $install $name))) { throw "TagLib install is incomplete: $name" }
    }
    [IO.File]::WriteAllText($stamp, $stampText)
}
finally {
    if (Test-Path -LiteralPath $stage) { Remove-Item -LiteralPath $stage -Recurse -Force }
}
Write-Output "Verified and built TagLib $($lock.taglib.version) (tag.dll)."