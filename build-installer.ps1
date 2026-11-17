param(
    [ValidatePattern('^\d+\.\d+\.\d+$')]
    [string]$Version = '2.0.0',
    [string]$WinSapRoot = (Join-Path (Split-Path $PSScriptRoot -Parent) 'winsap'),
    [string]$CompilerPath,
    [switch]$SkipBuild,
    [switch]$KeepStaging
)

$ErrorActionPreference = 'Stop'
$ProgressPreference = 'SilentlyContinue'
foreach ($relative in @('src\winsap.sln','src\common\wsap.ico','LICENSE','THIRD_PARTY_NOTICES.md')) {
    if (-not (Test-Path -LiteralPath (Join-Path $WinSapRoot $relative) -PathType Leaf)) {
        throw "WinSap source is incomplete: $(Join-Path $WinSapRoot $relative). Clone winsap beside wplayer, or supply -WinSapRoot."
    }
}
$WinSapRoot = (Resolve-Path -LiteralPath $WinSapRoot).ProviderPath
$winSapExecutable = Join-Path $WinSapRoot 'bin\x64\Release\winsap.exe'
if ($SkipBuild -and -not (Test-Path -LiteralPath $winSapExecutable -PathType Leaf)) {
    throw "WinSap Release x64 output is missing: $winSapExecutable. Run build-installer.ps1 without -SkipBuild to build both apps."
}
$output = Join-Path $PSScriptRoot 'artifacts\installer'
$tools = Join-Path $PSScriptRoot 'artifacts\installer-tools'
$vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
if (-not (Test-Path -LiteralPath $vswhere)) { throw 'Visual Studio 2022 C++ build tools are required to package the WinSap runtime.' }
$vs = & $vswhere -latest -products '*' -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
if ($LASTEXITCODE -ne 0 -or -not $vs) { throw 'Visual Studio C++ build tools could not be located.' }

if (-not $CompilerPath) {
    $command = Get-Command makensis.exe -ErrorAction SilentlyContinue
    if ($command) { $CompilerPath = $command.Source }
    else {
        $compiler = Join-Path $tools 'compiler'
        $CompilerPath = Get-ChildItem -LiteralPath $compiler -Filter makensis.exe -Recurse -ErrorAction SilentlyContinue | Sort-Object { $_.FullName.Length } | Select-Object -First 1 -ExpandProperty FullName
        if (-not $CompilerPath) {
            . (Join-Path $PSScriptRoot 'download-helper.ps1')
            $nsis = Get-Dependency -Name 'nsis' -Cache $tools -TimeoutSec 120 -FileName { param($v) "nsis-$v.zip" } -Entry ([pscustomobject]@{
                version = '3.13'
                url     = 'https://github.com/tauri-apps/binary-releases/releases/download/nsis-3.13/nsis-3.13.zip'
                sha256  = 'BA63DFFC4410EE89193E1CB5A41989991BD77C61068DA17E3156D136B7B0B3D8'
            }) -Latest { Get-GitHubReleaseAsset 'tauri-apps/binary-releases' '^nsis-[\d.]+\.zip$' '^nsis-' { param($tag) $tag -replace '^nsis-', '' } }
            Add-Type -AssemblyName System.IO.Compression.FileSystem
            [IO.Compression.ZipFile]::ExtractToDirectory($nsis.Path, $compiler)
            $CompilerPath = Get-ChildItem -LiteralPath $compiler -Filter makensis.exe -Recurse | Sort-Object { $_.FullName.Length } | Select-Object -First 1 -ExpandProperty FullName
        }
    }
}
if (-not (Test-Path -LiteralPath $CompilerPath)) { throw "NSIS compiler not found: $CompilerPath" }

$redist = Get-ChildItem (Join-Path $vs 'VC\Redist\MSVC') -Directory | Where-Object {
    $_.Name -match '^\d+\.\d+\.\d+$' -and (Test-Path -LiteralPath (Join-Path $_.FullName 'x64\Microsoft.VC143.CRT'))
} | Sort-Object { [version]$_.Name } -Descending | Select-Object -First 1
if (-not $redist) { throw 'The Visual Studio x64 Microsoft.VC143.CRT redistributable directory is missing.' }

[IO.Directory]::CreateDirectory($output) | Out-Null
$stage = Join-Path $output ('staging-' + [guid]::NewGuid().ToString('N'))
$player = Join-Path $stage 'WPlayer'
$winsap = Join-Path $stage 'WinSap'
$prerequisites = Join-Path $stage '.prerequisites'
foreach ($directory in @($stage, $player, $winsap, $prerequisites)) { [IO.Directory]::CreateDirectory($directory) | Out-Null }
try {
    if (-not $SkipBuild) {
        & (Join-Path $PSScriptRoot 'build.ps1') -Publish | Out-Host
        $msbuild = Join-Path $vs 'MSBuild\Current\Bin\MSBuild.exe'
        & $msbuild (Join-Path $WinSapRoot 'src\winsap.sln') /p:Configuration=Release /p:Platform=x64 /nologo /v:minimal | Out-Host
        if ($LASTEXITCODE -ne 0) { throw 'WinSap Release x64 build failed.' }
    }
    $published = Join-Path $PSScriptRoot 'bin'
    if (-not (Test-Path -LiteralPath $winSapExecutable -PathType Leaf)) {
        throw "WinSap build did not produce the expected Release x64 executable: $winSapExecutable"
    }
    foreach ($name in @('wplayer.exe','tag.dll','wplayer.ico','LICENSE','licenses\TagLib-LGPL-2.1.txt','licenses\TagLib-NOTICE.txt')) {
        if (-not (Test-Path -LiteralPath (Join-Path $published $name))) { throw "WPlayer publish is incomplete: $name. Run build.ps1 -Publish." }
    }
    # WPlayer 2.0 is native; a 1.x publish left in bin would ship a .NET app that needs a runtime the installer no longer provides.
    foreach ($name in @('wplayer.dll','wplayer.runtimeconfig.json','wplayer_native.dll','TagLibSharp.dll','coreclr.dll','hostfxr.dll')) {
        if (Test-Path -LiteralPath (Join-Path $published $name)) { throw "bin still holds the .NET 1.x file $name. Run build.ps1 -Publish." }
    }
    $productVersion = (Get-Item -LiteralPath (Join-Path $published 'wplayer.exe')).VersionInfo.ProductVersion
    if ($productVersion -ne $Version) { throw "bin\wplayer.exe is version $productVersion, not $Version. Run build.ps1 -Publish." }
    Get-ChildItem -LiteralPath $published | ForEach-Object {
        Copy-Item -LiteralPath $_.FullName -Destination $player -Recurse
    }
    Copy-Item -LiteralPath $winSapExecutable -Destination (Join-Path $winsap 'winsap.exe')
    Copy-Item -LiteralPath (Join-Path $WinSapRoot 'src\common\wsap.ico') -Destination (Join-Path $winsap 'winsap.ico')
    $shellIcons = foreach ($app in @(
        @{ Name='WPLAYER'; Directory=$player; File='wplayer.ico' },
        @{ Name='WINSAP'; Directory=$winsap; File='winsap.ico' })) {
        $source = Join-Path $app.Directory $app.File
        $hash = (Get-FileHash -LiteralPath $source).Hash.Substring(0, 16).ToLowerInvariant()
        $name = [IO.Path]::GetFileNameWithoutExtension($app.File) + '-shell-' + $hash + '.ico'
        Copy-Item -LiteralPath $source -Destination (Join-Path $app.Directory $name)
        '!define ' + $app.Name + '_SHELL_ICON "' + $name + '"'
    }
    [IO.File]::WriteAllLines((Join-Path $prerequisites 'shell-icons.nsh'),
        [string[]]$shellIcons, [Text.UTF8Encoding]::new($true))
    foreach ($name in @('LICENSE','THIRD_PARTY_NOTICES.md')) {
        Copy-Item -LiteralPath (Join-Path $WinSapRoot $name) -Destination (Join-Path $winsap $name)
    }
    Copy-Item -LiteralPath (Join-Path $PSScriptRoot 'LICENSE') -Destination (Join-Path $stage 'LICENSE')
    foreach ($dll in Get-ChildItem (Join-Path $redist.FullName 'x64\Microsoft.VC143.CRT') -Filter '*.dll' -File) {
        Copy-Item -LiteralPath $dll.FullName -Destination (Join-Path $winsap $dll.Name)
    }
    foreach ($name in @('msvcp140.dll','vcruntime140.dll','vcruntime140_1.dll')) {
        if (-not (Test-Path -LiteralPath (Join-Path $winsap $name))) { throw "A required native runtime is missing: $name" }
    }
    [IO.Directory]::CreateDirectory((Join-Path $winsap 'licenses')) | Out-Null
    Copy-Item -LiteralPath (Join-Path $PSScriptRoot 'installer\MSVC-RUNTIME-NOTICE.txt') -Destination (Join-Path $winsap 'licenses')

    $files = @(Get-ChildItem -LiteralPath $stage -File -Recurse | Where-Object {
        -not $_.FullName.StartsWith($prerequisites + '\', [StringComparison]::OrdinalIgnoreCase)
    } | Sort-Object FullName)
    $installLines = [Collections.Generic.List[string]]::new()
    $uninstallLines = [Collections.Generic.List[string]]::new()
    $checkLines = [Collections.Generic.List[string]]::new()
    $checkLines.Add('ClearErrors')
    $manifest = foreach ($file in $files) {
        $relative = $file.FullName.Substring($stage.Length + 1)
        $directory = Split-Path -Parent $relative
        $destination = '$INSTDIR'
        if ($directory) { $destination += '\' + $directory }
        $installLines.Add('SetOutPath "' + $destination + '"')
        $installLines.Add('File "' + $file.FullName + '"')
        $uninstallLines.Add('${If} ${FileExists} "$INSTDIR\' + $relative + '"')
        $uninstallLines.Add('  ClearErrors')
        $uninstallLines.Add('  Delete "$INSTDIR\' + $relative + '"')
        $uninstallLines.Add('  ${If} ${Errors}')
        $uninstallLines.Add('    MessageBox MB_OK|MB_ICONSTOP "Close WinSap and WPlayer and retry uninstall. No personal files were removed." /SD IDOK')
        $uninstallLines.Add('    SetErrorLevel 1603')
        $uninstallLines.Add('    Abort')
        $uninstallLines.Add('  ${EndIf}')
        $uninstallLines.Add('${EndIf}')
        $checkLines.Add('${If} ${FileExists} "$INSTDIR\' + $relative + '"')
        $checkLines.Add('  ClearErrors')
        $checkLines.Add('  FileOpen $8 "$INSTDIR\' + $relative + '" a')
        $checkLines.Add('  ${If} ${Errors}')
        $checkLines.Add('    MessageBox MB_OK|MB_ICONSTOP "Close WinSap and WPlayer, and check that their installed files are writable, before continuing." /SD IDOK')
        $checkLines.Add('    SetErrorLevel 1618')
        $checkLines.Add('    Abort')
        $checkLines.Add('  ${EndIf}')
        $checkLines.Add('  FileClose $8')
        $checkLines.Add('${EndIf}')
        [pscustomobject]@{ Path = $relative; Size = $file.Length; SHA256 = (Get-FileHash -LiteralPath $file.FullName -Algorithm SHA256).Hash }
    }
    $directories = $files | ForEach-Object {
        $relative = $_.FullName.Substring($stage.Length + 1)
        $directory = Split-Path -Parent $relative
        while ($directory) { $directory; $directory = Split-Path -Parent $directory }
    } | Sort-Object -Unique | Sort-Object Length -Descending
    foreach ($directory in $directories) {
        $uninstallLines.Add('ClearErrors')
        $uninstallLines.Add('RMDir "$INSTDIR\' + $directory + '"')
        $uninstallLines.Add('${If} ${Errors}')
        $uninstallLines.Add('  DetailPrint "Folder retained (additional files or restricted access): $INSTDIR\' + $directory + '"')
        $uninstallLines.Add('  ClearErrors')
        $uninstallLines.Add('${EndIf}')
    }
    $encoding = [Text.UTF8Encoding]::new($true)
    foreach ($entry in @(
        @{ Name='install-files.nsh'; Lines=$installLines },
        @{ Name='uninstall-files.nsh'; Lines=$uninstallLines },
        @{ Name='check-files.nsh'; Lines=$checkLines })) {
        [IO.File]::WriteAllLines((Join-Path $prerequisites $entry.Name), [string[]]$entry.Lines, $encoding)
    }
    $installer = Join-Path $output "wavedsp-audio-setup-$Version-x64.exe"
    & $CompilerPath /NOCONFIG /V2 "/DPAYLOAD=$stage" "/DVERSION=$Version" `
        "/DOUTPUT_FILE=$installer" (Join-Path $PSScriptRoot 'installer\WaveDSP.nsi') | Out-Host
    if ($LASTEXITCODE -ne 0) { throw 'Installer compilation failed.' }
    $release = [pscustomobject]@{
        Version = $Version; Runtime = "None: native x64 WPlayer with a static C++ runtime; WinSap ships its Visual C++ runtime DLLs"
        Installer = (Split-Path -Leaf $installer)
        SHA256 = (Get-FileHash -LiteralPath $installer -Algorithm SHA256).Hash
        Files = @($manifest)
    }
    [IO.File]::WriteAllText((Join-Path $output "wavedsp-audio-$Version-manifest.json"),
        ($release | ConvertTo-Json -Depth 5), [Text.UTF8Encoding]::new($false))
    [pscustomobject]@{ Installer=$installer; Compiler=$CompilerPath; Staging=$stage }
}
finally {
    if (-not $KeepStaging -and (Test-Path -LiteralPath $stage)) { Remove-Item -LiteralPath $stage -Recurse -Force }
}
