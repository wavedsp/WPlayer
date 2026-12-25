param(
    [ValidatePattern('^\d+\.\d+\.\d+$')]
    [string]$Version,
    [string]$WinSapRoot = (Join-Path (Split-Path $PSScriptRoot -Parent) 'winsap'),
    [string]$CompilerPath,
    [ValidateSet('x64', 'ARM64')]
    [string]$Architecture = 'x64',
    [switch]$SkipBuild,
    [switch]$KeepStaging
)

$ErrorActionPreference = 'Stop'
if (-not $Version) {
    # The version is set only in src\Win32\version.h.
    $header = Get-Content -Raw -LiteralPath (Join-Path $PSScriptRoot 'src\Win32\version.h')
    $Version = (@('MAJOR', 'MINOR', 'PATCH') | ForEach-Object { [regex]::Match($header, "WPLAYER_VERSION_$_\s+(\d+)").Groups[1].Value }) -join '.'
}
$ProgressPreference = 'SilentlyContinue'
foreach ($relative in @('src\winsap.sln','src\common\wsap.ico','LICENSE','THIRD_PARTY_NOTICES.md')) {
    if (-not (Test-Path -LiteralPath (Join-Path $WinSapRoot $relative) -PathType Leaf)) {
        throw "WinSap source is incomplete: $(Join-Path $WinSapRoot $relative). Clone winsap beside wplayer, or supply -WinSapRoot."
    }
}
$WinSapRoot = (Resolve-Path -LiteralPath $WinSapRoot).ProviderPath
# The x64 installer packages bin\ and WinSap's x64 build; the ARM64 one bin-arm64\ and WinSap's ARM64 build.
$arch = $Architecture.ToLowerInvariant()
$winSapExecutable = Join-Path $WinSapRoot "bin\$arch\Release\winsap.exe"
if ($SkipBuild -and -not (Test-Path -LiteralPath $winSapExecutable -PathType Leaf)) {
    throw "WinSap Release $Architecture output is missing: $winSapExecutable. Run build-installer.ps1 without -SkipBuild to build both apps."
}
# PE machine type of an executable: 0x8664 for x64, 0xAA64 for ARM64.
function Get-PeMachine([string]$Path) {
    $bytes = [IO.File]::ReadAllBytes($Path)
    return [BitConverter]::ToUInt16($bytes, [BitConverter]::ToInt32($bytes, 0x3C) + 4)
}
$machine = if ($Architecture -eq 'x64') { 0x8664 } else { 0xAA64 }
$output = Join-Path $PSScriptRoot 'artifacts\installer'
$tools = Join-Path $PSScriptRoot 'artifacts\installer-tools'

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

[IO.Directory]::CreateDirectory($output) | Out-Null
$stage = Join-Path $output ('staging-' + [guid]::NewGuid().ToString('N'))
$player = Join-Path $stage 'WPlayer'
$winsap = Join-Path $stage 'WinSap'
$prerequisites = Join-Path $stage '.prerequisites'
foreach ($directory in @($stage, $player, $winsap, $prerequisites)) { [IO.Directory]::CreateDirectory($directory) | Out-Null }
try {
    if (-not $SkipBuild) {
        if ($Architecture -eq 'x64') { & (Join-Path $PSScriptRoot 'build.ps1') -Publish -NoArm64 | Out-Host }
        else { & (Join-Path $PSScriptRoot 'build.ps1') -Publish | Out-Host }
        # WinSap's build.ps1 picks the Visual Studio toolset and MSVC version; it throws on failure.
        & (Join-Path $WinSapRoot 'build.ps1') -Configuration Release -Platform $Architecture | Out-Host
    }
    $published = Join-Path $PSScriptRoot $(if ($Architecture -eq 'x64') { 'bin' } else { 'bin-arm64' })
    if (-not (Test-Path -LiteralPath $winSapExecutable -PathType Leaf)) {
        throw "WinSap build did not produce the expected Release $Architecture executable: $winSapExecutable"
    }
    foreach ($name in @('wplayer.exe','tag.dll','wplayer.ico','LICENSE','licenses\TagLib-LGPL-2.1.txt','licenses\TagLib-NOTICE.txt')) {
        if (-not (Test-Path -LiteralPath (Join-Path $published $name))) { throw "WPlayer publish is incomplete: $name. Run build.ps1 -Publish." }
    }
    foreach ($path in @((Join-Path $published 'wplayer.exe'), (Join-Path $published 'tag.dll'), $winSapExecutable)) {
        if ((Get-PeMachine $path) -ne $machine) { throw "$path is not an $Architecture binary. Run build.ps1 -Publish." }
    }
    # WPlayer 2.0 is native; a 1.x publish left in bin would ship a .NET app that needs a runtime the installer no longer provides.
    foreach ($name in @('wplayer.dll','wplayer.runtimeconfig.json','wplayer_native.dll','TagLibSharp.dll','coreclr.dll','hostfxr.dll')) {
        if (Test-Path -LiteralPath (Join-Path $published $name)) { throw "bin still holds the .NET 1.x file $name. Run build.ps1 -Publish." }
    }
    $productVersion = (Get-Item -LiteralPath (Join-Path $published 'wplayer.exe')).VersionInfo.ProductVersion
    if ($productVersion -ne $Version) { throw "$published\wplayer.exe is version $productVersion, not $Version. Run build.ps1 -Publish." }
    # Total Commander installs its plugin from the zip itself.
    Get-ChildItem -LiteralPath $published | Where-Object Name -ne 'WPlayer_wlx.zip' | ForEach-Object {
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
    $installer = Join-Path $output "wavedsp-audio-setup-$Version-$arch.exe"
    & $CompilerPath /NOCONFIG /V2 "/DPAYLOAD=$stage" "/DVERSION=$Version" "/DARCH=$Architecture" `
        "/DOUTPUT_FILE=$installer" (Join-Path $PSScriptRoot 'installer\WaveDSP.nsi') | Out-Host
    if ($LASTEXITCODE -ne 0) { throw 'Installer compilation failed.' }
    $release = [pscustomobject]@{
        Version = $Version; Runtime = "None: native $Architecture WPlayer and WinSap with static C++ runtimes"
        Installer = (Split-Path -Leaf $installer)
        SHA256 = (Get-FileHash -LiteralPath $installer -Algorithm SHA256).Hash
        Files = @($manifest)
    }
    $manifestName = if ($Architecture -eq 'x64') { "wavedsp-audio-$Version-manifest.json" } else { "wavedsp-audio-$Version-$arch-manifest.json" }
    [IO.File]::WriteAllText((Join-Path $output $manifestName),
        ($release | ConvertTo-Json -Depth 5), [Text.UTF8Encoding]::new($false))
    [pscustomobject]@{ Installer=$installer; Compiler=$CompilerPath; Staging=$stage }
}
finally {
    if (-not $KeepStaging -and (Test-Path -LiteralPath $stage)) { Remove-Item -LiteralPath $stage -Recurse -Force }
}
