param(
    [ValidateSet('Debug', 'Release')]
    [string]$Configuration = 'Release',
    [switch]$Test,
    [switch]$Publish,
    [switch]$Portable
)

$ErrorActionPreference = 'Stop'
if ($Portable) { $Publish = $true }
$project = Join-Path $PSScriptRoot 'src\WPlayer\WPlayer.csproj'
dotnet build $project -c $Configuration --nologo -v minimal
if ($LASTEXITCODE -ne 0) { throw 'WPlayer build failed.' }

if ($Test) {
    dotnet run --project (Join-Path $PSScriptRoot 'tests\WPlayer.Tests\WPlayer.Tests.csproj') -c $Configuration
    if ($LASTEXITCODE -ne 0) { throw 'WPlayer tests failed.' }
}

if ($Publish) {
    $published = Join-Path $PSScriptRoot ('artifacts\publish-' + [guid]::NewGuid().ToString('N'))
    try {
        dotnet publish $project -c $Configuration -r win-x64 --self-contained false `
            -p:DebugType=None -p:DebugSymbols=false -o $published --nologo -v minimal
        if ($LASTEXITCODE -ne 0) { throw 'WPlayer publish failed.' }
        $config = Get-Content (Join-Path $published 'wplayer.runtimeconfig.json') -Raw | ConvertFrom-Json
        $frameworks = @($config.runtimeOptions.frameworks)
        if ($config.runtimeOptions.includedFrameworks -or
            @($frameworks | Where-Object { $_.name -eq 'Microsoft.WindowsDesktop.App' -and $_.version -match '^10\.0\.' }).Count -ne 1) {
            throw 'Published WPlayer must use the shared .NET 10 Windows Desktop runtime.'
        }
        foreach ($name in @('wplayer.exe','wplayer.dll','wplayer_native.dll','TagLibSharp.dll')) {
            if (-not (Test-Path -LiteralPath (Join-Path $published $name))) { throw "Publish is incomplete: $name" }
        }
        foreach ($name in @('coreclr.dll','hostfxr.dll','hostpolicy.dll')) {
            if (Test-Path -LiteralPath (Join-Path $published $name)) { throw "Publish unexpectedly bundles the runtime: $name" }
        }
        $destination = Join-Path $PSScriptRoot 'bin'
        # A stale app-local hostfxr.dll from an older self-contained publish would make the app ignore the shared runtime.
        if (Test-Path -LiteralPath $destination) { Remove-Item -LiteralPath $destination -Recurse -Force }
        [IO.Directory]::CreateDirectory($destination) | Out-Null
        Get-ChildItem -LiteralPath $published | ForEach-Object {
            Copy-Item -LiteralPath $_.FullName -Destination $destination -Recurse -Force
        }
        Write-Output "WPlayer (requires the .NET 10 Desktop Runtime): $(Join-Path $PSScriptRoot 'bin\wplayer.exe')"
    }
    finally {
        if (Test-Path -LiteralPath $published) { Remove-Item -LiteralPath $published -Recurse -Force }
    }
}
