param(
    [Parameter(Mandatory=$true)][string]$Staging,
    [Parameter(Mandatory=$true)][string]$Compiler,
    [string]$Version = '1.0.0'
)

$ErrorActionPreference = 'Stop'
$id = [guid]::NewGuid().ToString('N')
$testRoot = Join-Path (Split-Path $Staging -Parent) "test-$id"
$product = "WaveDSP Installer Test $id"
$keyName = "WaveDSP.Test.$id"
$registryPath = "HKCU:\Software\Microsoft\Windows\CurrentVersion\Uninstall\$keyName"
$desktop = [Environment]::GetFolderPath('DesktopDirectory')
$programs = [Environment]::GetFolderPath('Programs')
$install = Join-Path $testRoot ('installed apps ' + [char]0x97f3 + [char]0x9891)
$assertions = 0
$ownProcesses = [Collections.Generic.List[Diagnostics.Process]]::new()
[IO.Directory]::CreateDirectory($testRoot) | Out-Null
Add-Type -AssemblyName System.Drawing
$shellIcons = @{}
foreach ($app in @('WinSap','WPlayer')) {
    $name = $app.ToLowerInvariant()
    $hash = (Get-FileHash -LiteralPath (Join-Path $Staging "$app\$name.ico")).Hash.Substring(0, 16).ToLowerInvariant()
    $shellIcons[$app] = "$name-shell-$hash.ico"
}

function Assert([bool]$Condition, [string]$Message) {
    if (-not $Condition) { throw $Message }
    $script:assertions++
}
function Get-UserSettingsState {
    $state = [ordered]@{}
    foreach ($name in @('.wplayer','.wvista')) {
        $path = Join-Path ([Environment]::GetFolderPath('UserProfile')) $name
        $state[$name] = Test-Path -LiteralPath $path
        if ($state[$name]) {
            foreach ($entry in Get-ChildItem -LiteralPath $path -Force -Recurse | Sort-Object FullName) {
                $state[$entry.FullName] = if ($entry.PSIsContainer) { 'directory' } else {
                    (Get-FileHash -LiteralPath $entry.FullName).Hash
                }
            }
        }
    }
    $registry = 'HKCU:\Software\WangTian\WinSap'
    $state[$registry] = Test-Path -LiteralPath $registry
    if ($state[$registry]) {
        foreach ($key in @((Get-Item -LiteralPath $registry)) + @(Get-ChildItem -LiteralPath $registry -Recurse) | Sort-Object Name) {
            $state[$key.Name] = @($key.GetValueNames() | Sort-Object | ForEach-Object {
                [ordered]@{ Name=$_; Kind=$key.GetValueKind($_).ToString()
                    Value=$key.GetValue($_, $null, [Microsoft.Win32.RegistryValueOptions]::DoNotExpandEnvironmentNames) }
            })
        }
    }
    return $state | ConvertTo-Json -Depth 10 -Compress
}
function Run-Setup([string]$Executable, [string]$Arguments, [int]$Expected = 0) {
    $process = Start-Process -FilePath $Executable -ArgumentList $Arguments -PassThru
    $ownProcesses.Add($process)
    if (-not $process.WaitForExit(45000)) { throw "Own test process $($process.Id) did not exit: $Executable" }
    Assert ($process.ExitCode -eq $Expected) "Expected exit $Expected but got $($process.ExitCode): $Executable"
}
function Compile-Test([string]$Name) {
    $file = Join-Path $testRoot "$Name.exe"
    $runtimeText = (Get-Content -LiteralPath (Join-Path (Split-Path $Staging -Parent) "wavedsp-audio-$Version-manifest.json") -Raw | ConvertFrom-Json).Runtime
    if ($runtimeText -notmatch '\.NET (\d+)\.(\d+)\.(\d+) Desktop Runtime') { throw "The release manifest has no shared runtime version: $runtimeText" }
    & $Compiler /NOCONFIG /V2 "/DPAYLOAD=$Staging" "/DVERSION=$Version" `
        "/DRUNTIME_VERSION=$($Matches[1]).$($Matches[2]).$($Matches[3])" "/DRUNTIME_LABEL=$($Matches[1]).$($Matches[2])" `
        "/DPRODUCT_KEY=$keyName" "/DPRODUCT_NAME=$product" `
        "/DOUTPUT_FILE=$file" (Join-Path $PSScriptRoot 'WaveDSP.nsi') | Out-Host
    if ($LASTEXITCODE -ne 0) { throw 'Test installer compilation failed.' }
    return $file
}
function Uninstall-Test {
    if (Test-Path -LiteralPath (Join-Path $install 'Uninstall.exe')) {
        Run-Setup (Join-Path $install 'Uninstall.exe') "/S"
        $deadline = [DateTime]::UtcNow.AddSeconds(20)
        while ((Test-Path $registryPath) -and [DateTime]::UtcNow -lt $deadline) { Start-Sleep -Milliseconds 100 }
        Assert (-not (Test-Path $registryPath)) 'Uninstaller completes its temporary child process'
        Start-Sleep -Milliseconds 200
    }
}

Add-Type -TypeDefinition @'
using System;
using System.Collections.Generic;
using System.Runtime.InteropServices;
using System.Text;
public sealed class InstallerControl {
    public IntPtr Handle;
    public string Text;
}
public sealed class InstallerShortcut {
    public string Target;
    public string WorkingDirectory;
    public string Icon;
    public int IconIndex;
}
[ComImport, Guid("000214F9-0000-0000-C000-000000000046"), InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
public interface InstallerShellLink {
    void GetPath([Out, MarshalAs(UnmanagedType.LPWStr)] StringBuilder path, int capacity, IntPtr data, uint flags);
    void GetIDList(out IntPtr list);
    void SetIDList(IntPtr list);
    void GetDescription([Out, MarshalAs(UnmanagedType.LPWStr)] StringBuilder text, int capacity);
    void SetDescription([MarshalAs(UnmanagedType.LPWStr)] string text);
    void GetWorkingDirectory([Out, MarshalAs(UnmanagedType.LPWStr)] StringBuilder path, int capacity);
    void SetWorkingDirectory([MarshalAs(UnmanagedType.LPWStr)] string path);
    void GetArguments([Out, MarshalAs(UnmanagedType.LPWStr)] StringBuilder text, int capacity);
    void SetArguments([MarshalAs(UnmanagedType.LPWStr)] string text);
    void GetHotkey(out short hotkey);
    void SetHotkey(short hotkey);
    void GetShowCmd(out int command);
    void SetShowCmd(int command);
    void GetIconLocation([Out, MarshalAs(UnmanagedType.LPWStr)] StringBuilder path, int capacity, out int index);
    void SetIconLocation([MarshalAs(UnmanagedType.LPWStr)] string path, int index);
}
public static class InstallerWindows {
    [StructLayout(LayoutKind.Sequential, CharSet=CharSet.Unicode)]
    private struct ShellFileInfo {
        public IntPtr Icon;
        public int Index;
        public uint Attributes;
        [MarshalAs(UnmanagedType.ByValTStr, SizeConst=260)] public string DisplayName;
        [MarshalAs(UnmanagedType.ByValTStr, SizeConst=80)] public string TypeName;
    }
    [DllImport("shell32.dll", CharSet=CharSet.Unicode)]
    private static extern IntPtr SHGetFileInfo(string path, uint attributes, out ShellFileInfo info, uint size, uint flags);
    [DllImport("shell32.dll", CharSet=CharSet.Unicode)]
    private static extern void SHChangeNotify(int change, uint flags, string first, IntPtr second);
    [DllImport("user32.dll")] public static extern bool DestroyIcon(IntPtr icon);
    private delegate bool Callback(IntPtr h, IntPtr p);
    [DllImport("user32.dll")] private static extern bool EnumWindows(Callback callback, IntPtr parameter);
    [DllImport("user32.dll")] private static extern bool EnumChildWindows(IntPtr parent, Callback callback, IntPtr parameter);
    [DllImport("user32.dll")] private static extern uint GetWindowThreadProcessId(IntPtr h, out uint id);
    [DllImport("user32.dll", CharSet=CharSet.Unicode)] private static extern int GetWindowText(IntPtr h, StringBuilder text, int length);
    [DllImport("user32.dll", EntryPoint="SendMessageTimeoutW", CharSet=CharSet.Unicode)]
    private static extern IntPtr ReadText(IntPtr h, uint message, IntPtr capacity, StringBuilder text, uint flags, uint timeout, out IntPtr result);
    [DllImport("user32.dll")] private static extern bool IsWindowVisible(IntPtr h);
    [DllImport("user32.dll")] public static extern bool IsWindowEnabled(IntPtr h);
    [DllImport("user32.dll")] public static extern IntPtr GetDlgItem(IntPtr h, int id);
    [DllImport("user32.dll")] private static extern IntPtr GetParent(IntPtr h);
    [DllImport("user32.dll")] private static extern int GetDlgCtrlID(IntPtr h);
    [DllImport("user32.dll", EntryPoint="GetWindowLongW")] private static extern int GetWindowLong(IntPtr h, int index);
    [DllImport("user32.dll", CharSet=CharSet.Unicode)] public static extern IntPtr SendMessage(IntPtr h, uint message, IntPtr w, IntPtr l);
    [DllImport("user32.dll", CharSet=CharSet.Unicode)] public static extern bool PostMessage(IntPtr h, uint message, IntPtr w, IntPtr l);
    public static bool Click(IntPtr h) {
        int type = GetWindowLong(h, -16) & 15;
        if (type <= 1)
            return PostMessage(GetParent(h), 0x0111, new IntPtr(GetDlgCtrlID(h)), h);
        return PostMessage(h, 0x00F5, IntPtr.Zero, IntPtr.Zero);
    }
    public static InstallerShortcut ReadShortcut(string path) {
        var link = Activator.CreateInstance(Type.GetTypeFromCLSID(new Guid("00021401-0000-0000-C000-000000000046")));
        try {
            ((System.Runtime.InteropServices.ComTypes.IPersistFile)link).Load(path, 0);
            var target = new StringBuilder(32768);
            var directory = new StringBuilder(32768);
            var icon = new StringBuilder(32768);
            int iconIndex;
            ((InstallerShellLink)link).GetPath(target, target.Capacity, IntPtr.Zero, 4);
            ((InstallerShellLink)link).GetWorkingDirectory(directory, directory.Capacity);
            ((InstallerShellLink)link).GetIconLocation(icon, icon.Capacity, out iconIndex);
            return new InstallerShortcut { Target=target.ToString(), WorkingDirectory=directory.ToString(), Icon=icon.ToString(), IconIndex=iconIndex };
        }
        finally { Marshal.FinalReleaseComObject(link); }
    }
    public static void SetShortcutIcon(string path, string icon) {
        var link = Activator.CreateInstance(Type.GetTypeFromCLSID(new Guid("00021401-0000-0000-C000-000000000046")));
        try {
            var file = (System.Runtime.InteropServices.ComTypes.IPersistFile)link;
            file.Load(path, 0);
            ((InstallerShellLink)link).SetIconLocation(icon, 0);
            file.Save(path, true);
            SHChangeNotify(0x2000, 0x1005, path, IntPtr.Zero);
        }
        finally { Marshal.FinalReleaseComObject(link); }
    }
    public static IntPtr ShellIcon(string path) {
        ShellFileInfo info;
        if (SHGetFileInfo(path, 0, out info, (uint)Marshal.SizeOf(typeof(ShellFileInfo)), 0x100) == IntPtr.Zero)
            throw new InvalidOperationException("Cannot resolve the Shell icon: " + path);
        return info.Icon;
    }
    public static List<InstallerControl> Controls(int process) {
        var result = new List<InstallerControl>();
        Callback add = (h, p) => {
            if (!IsWindowVisible(h)) return true;
            var text = new StringBuilder(4096);
            IntPtr length;
            if (ReadText(h, 0x000D, new IntPtr(text.Capacity), text, 2, 200, out length) == IntPtr.Zero)
                GetWindowText(h, text, text.Capacity);
            result.Add(new InstallerControl { Handle=h, Text=text.ToString() });
            return true;
        };
        EnumWindows((h,p) => {
            uint id; GetWindowThreadProcessId(h, out id);
            if (id == process && IsWindowVisible(h)) {
                add(h,p);
                EnumChildWindows(h, add, IntPtr.Zero);
            }
            return true;
        }, IntPtr.Zero);
        return result;
    }
}
'@

function Get-ShellQuarter([string]$Path, [string]$App) {
    $handle = [InstallerWindows]::ShellIcon($Path)
    Assert ($handle -ne [IntPtr]::Zero) "Shell returns an actual shortcut icon: $Path"
    try {
        $icon = [Drawing.Icon]::FromHandle($handle)
        try {
            $bitmap = $icon.ToBitmap()
            try {
                $x = if ($App -eq 'WinSap') { 0.91 } else { 0.78 }
                $y = if ($App -eq 'WinSap') { 0.25 } else { 0.22 }
                return $bitmap.GetPixel([int][Math]::Floor($bitmap.Width * $x), [int][Math]::Floor($bitmap.Height * $y))
            }
            finally { $bitmap.Dispose() }
        }
        finally { $icon.Dispose() }
    }
    finally { [InstallerWindows]::DestroyIcon($handle) | Out-Null }
}
function Set-LegacyYellowIcon([string]$Path) {
    $source = [Drawing.Icon]::new($Path, 32, 32)
    try { $bitmap = $source.ToBitmap() }
    finally { $source.Dispose() }
    try {
        for ($y=0; $y -lt 16; $y++) {
            for ($x=16; $x -lt 32; $x++) {
                $color = $bitmap.GetPixel($x, $y)
                if ($color.R -gt 200 -and $color.R -gt $color.G * 1.1 -and $color.G -gt $color.B * 1.2) {
                    $bitmap.SetPixel($x, $y, [Drawing.Color]::FromArgb($color.A, 245, 218, 50))
                }
            }
        }
        $handle = $bitmap.GetHicon()
        try {
            $icon = [Drawing.Icon]::FromHandle($handle)
            try {
                $stream = [IO.File]::Create($Path)
                try { $icon.Save($stream) }
                finally { $stream.Dispose() }
            }
            finally { $icon.Dispose() }
        }
        finally { [InstallerWindows]::DestroyIcon($handle) | Out-Null }
    }
    finally { $bitmap.Dispose() }
}

function Wait-Control([Diagnostics.Process]$Process, [string]$Text) {
    $end = [DateTime]::UtcNow.AddSeconds(20)
    do {
        if ($Process.HasExited) { throw "Installer UI exited before showing: $Text" }
        $control = [InstallerWindows]::Controls($Process.Id) | Where-Object { $_.Text -like "*$Text*" } | Select-Object -First 1
        if ($control) { return $control }
        Start-Sleep -Milliseconds 80
    } while ([DateTime]::UtcNow -lt $end)
    $visible = ([InstallerWindows]::Controls($Process.Id) | ForEach-Object Text) -join ' | '
    throw "Installer UI did not show: $Text. Visible controls: $visible"
}
function Click-Control($Control) {
    $end = [DateTime]::UtcNow.AddSeconds(20)
    while (-not [InstallerWindows]::IsWindowEnabled($Control.Handle) -and [DateTime]::UtcNow -lt $end) {
        Start-Sleep -Milliseconds 80
    }
    Assert ([InstallerWindows]::IsWindowEnabled($Control.Handle)) "A tested control must be enabled: $($Control.Text)"
    Assert ([InstallerWindows]::Click($Control.Handle)) "A tested control accepts its click: $($Control.Text)"
    Start-Sleep -Milliseconds 100
}
function Cancel-Ui([Diagnostics.Process]$Process) {
    Click-Control (Wait-Control $Process 'Cancel')
    Click-Control (Wait-Control $Process '&Yes')
    Assert ($Process.WaitForExit(10000)) 'Cancelled installer UI exits normally'
}
function Test-DesktopRuntime([string]$Root) {
    if (-not $Root) { return $false }
    foreach ($version in @(Get-ChildItem -LiteralPath (Join-Path $Root 'shared\Microsoft.WindowsDesktop.App') -Directory -Filter '10.0.*' -ErrorAction SilentlyContinue)) {
        if (Test-Path -LiteralPath (Join-Path $Root "shared\Microsoft.NETCore.App\$($version.Name)\coreclr.dll")) { return $true }
    }
    return $false
}
$machineRuntimeRoot = (Get-ItemProperty 'HKLM:\SOFTWARE\WOW6432Node\dotnet\Setup\InstalledVersions\x64' -ErrorAction SilentlyContinue).InstallLocation
if (-not $machineRuntimeRoot) { $machineRuntimeRoot = Join-Path $env:ProgramFiles 'dotnet' }
$machineRuntimeRoot = $machineRuntimeRoot.TrimEnd('\')
$hasMachineRuntime = Test-DesktopRuntime $machineRuntimeRoot
$runtimeRoot = if ($hasMachineRuntime) { $machineRuntimeRoot } else {
    @($env:DOTNET_ROOT, (Join-Path $env:USERPROFILE '.dotnet')) | Where-Object { Test-DesktopRuntime $_ } | Select-Object -First 1
}
if (-not $runtimeRoot) { throw 'The .NET 10 Desktop Runtime is required to run the installer tests.' }
$runtimeRoot = $runtimeRoot.TrimEnd('\')
$setupRuntimeOption = if ($hasMachineRuntime) { '' } else { '/NORUNTIME ' }
if (-not $hasMachineRuntime) { Write-Output "No machine-wide .NET 10 Desktop Runtime: using $runtimeRoot and installing with /NORUNTIME." }
function Smoke-App([string]$Path) {
    $oldRoot = $env:DOTNET_ROOT
    $oldRootX64 = $env:DOTNET_ROOT_X64
    try {
        $env:DOTNET_ROOT = if ($hasMachineRuntime) { $null } else { $runtimeRoot }
        $env:DOTNET_ROOT_X64 = $env:DOTNET_ROOT
        $process = Start-Process -FilePath $Path -WorkingDirectory (Split-Path $Path -Parent) -PassThru
    }
    finally {
        $env:DOTNET_ROOT = $oldRoot
        $env:DOTNET_ROOT_X64 = $oldRootX64
    }
    $ownProcesses.Add($process)
    $end = [DateTime]::UtcNow.AddSeconds(20)
    do {
        Start-Sleep -Milliseconds 100
        $process.Refresh()
        if ($process.HasExited) { throw "Installed app exited before opening: $Path" }
    } while ($process.MainWindowHandle -eq 0 -and [DateTime]::UtcNow -lt $end)
    Assert ($process.MainWindowHandle -ne 0 -and $process.Responding) "Installed app opens responsively: $Path"
    if ([IO.Path]::GetFileName($Path) -eq 'wplayer.exe') {
        $runtime = @($process.Modules | Where-Object ModuleName -eq 'coreclr.dll')
        Assert ($runtime.Count -eq 1 -and $runtime[0].FileName.StartsWith((Join-Path $runtimeRoot 'shared\Microsoft.NETCore.App\10.0.'), [StringComparison]::OrdinalIgnoreCase)) 'WPlayer loads the shared .NET 10 runtime'
        Assert (-not (Test-Path -LiteralPath (Join-Path (Split-Path $Path -Parent) 'coreclr.dll'))) 'Installed WPlayer does not bundle the .NET runtime'
        foreach ($kind in @(0,1)) {
            $handle = [InstallerWindows]::SendMessage($process.MainWindowHandle, 0x007F, [IntPtr]$kind, [IntPtr]::Zero)
            Assert ($handle -ne [IntPtr]::Zero) "WPlayer exposes native window icon $kind"
            $icon = [Drawing.Icon]::FromHandle($handle)
            try {
                $bitmap = $icon.ToBitmap()
                try {
                    $color = $bitmap.GetPixel([int][Math]::Floor($bitmap.Width * 0.78), [int][Math]::Floor($bitmap.Height * 0.22))
                    Assert ($color.R -gt 200 -and $color.R -gt $color.G * 1.1 -and $color.G -gt $color.B * 1.2) "WPlayer's native small/large window icon $kind is orange"
                }
                finally { $bitmap.Dispose() }
            }
            finally { $icon.Dispose() }
        }
    }
    if ([IO.Path]::GetFileName($Path) -eq 'winsap.exe') {
        $crt = @($process.Modules | Where-Object ModuleName -eq 'MSVCP140.dll')
        Assert ($crt.Count -eq 1 -and $crt[0].FileName -eq (Join-Path (Split-Path $Path -Parent) 'msvcp140.dll')) 'WinSap uses its bundled app-local C++ runtime'
    }
    Assert ($process.CloseMainWindow()) "Installed app accepts normal close: $Path"
    Assert ($process.WaitForExit(10000) -and $process.ExitCode -eq 0) "Installed app closes normally: $Path"
}

$normal = Compile-Test 'normal'
$manifestPath = Join-Path (Split-Path $Staging -Parent) "wavedsp-audio-$Version-manifest.json"
$manifest = Get-Content -LiteralPath $manifestPath -Raw | ConvertFrom-Json

try {
    Assert (-not (Test-Path $registryPath)) 'Test uninstall registration starts absent'
    Run-Setup $normal "/S /ALLUSERS /D=$install" 740
    Assert (-not (Test-Path -LiteralPath $install)) 'Unelevated silent all-users installation fails without writing files'

    $ui = Start-Process $normal -PassThru
    $ownProcesses.Add($ui)
    Click-Control (Wait-Control $ui '&Next')
    Click-Control (Wait-Control $ui 'I &Agree')
    $all = Wait-Control $ui 'All users -'
    Assert ($all.Text -like '*Program Files*wavedsp*') 'All-users scope displays the Program Files default'
    $current = Wait-Control $ui 'Only me -'
    Assert ($current.Text.Contains((Join-Path $env:LOCALAPPDATA 'Programs\wavedsp'))) "Current-user scope displays the user-profile default: $($current.Text)"
    Click-Control $current
    Assert ([InstallerWindows]::SendMessage($current.Handle, 0x00F0, [IntPtr]::Zero, [IntPtr]::Zero).ToInt32() -eq 1) 'Current-user radio is selected before advancing without elevation'
    Click-Control (Wait-Control $ui '&Next')
    Wait-Control $ui (Join-Path $env:LOCALAPPDATA 'Programs\wavedsp') | Out-Null
    Cancel-Ui $ui

    $ui = Start-Process $normal -ArgumentList "$setupRuntimeOption/CURRENTUSER /D=$install" -PassThru
    $ownProcesses.Add($ui)
    Click-Control (Wait-Control $ui '&Next')
    Click-Control (Wait-Control $ui 'I &Agree')
    Wait-Control $ui '&Install' | Out-Null
    $text = ([InstallerWindows]::Controls($ui.Id) | ForEach-Object Text) -join ' | '
    Assert ($text -notmatch '(?i)\.NET|runtime requirements|recheck runtime') 'Directory page proceeds directly to installation without a .NET prerequisite page'
    Assert (-not (Test-Path -LiteralPath $install)) 'Applications are not copied before Install is selected'
    Click-Control (Wait-Control $ui '&Install')
    Wait-Control $ui 'WinSap and WPlayer are installed in separate subfolders.' | Out-Null
    $text = ([InstallerWindows]::Controls($ui.Id) | ForEach-Object Text) -join ' | '
    Assert ($text -match 'shared \.NET 10\.0 Desktop Runtime' -and $text -notmatch '(?i)download|runtime requirements') 'Finish page explains the shared .NET runtime without a download notice'
    Assert ((Test-Path -LiteralPath (Join-Path $install 'WPlayer\wplayer.exe')) -and
        -not (Test-Path -LiteralPath (Join-Path $install 'WPlayer\coreclr.dll'))) 'Interactive installation copies WPlayer without bundling the runtime'
    Click-Control (Wait-Control $ui '&Finish')
    Assert ($ui.WaitForExit(10000) -and $ui.ExitCode -eq 0) 'Interactive installation finishes normally'

    foreach ($app in @('WinSap','WPlayer')) {
        $alias = Join-Path $install "$app\$($app.ToLowerInvariant()).ico"
        Set-LegacyYellowIcon $alias
        $link = Join-Path $desktop "$product - $app.lnk"
        [InstallerWindows]::SetShortcutIcon($link, $alias)
        $legacy = Join-Path $testRoot "legacy-$app.lnk"
        Copy-Item -LiteralPath $link -Destination $legacy
        foreach ($path in @($link,$legacy)) {
            $yellow = Get-ShellQuarter $path $app
            Assert ($yellow.R -gt 150 -and $yellow.G -gt 150 -and $yellow.B -lt 100) "$app regression fixture reproduces a cached yellow shortcut"
        }
    }
    Run-Setup $normal "$setupRuntimeOption/S /CURRENTUSER /D=$install"
    foreach ($entry in $manifest.Files) {
        $path = Join-Path $install $entry.Path
        Assert ((Get-FileHash -LiteralPath $path -Algorithm SHA256).Hash -eq $entry.SHA256) "Installed payload matches its hash: $($entry.Path)"
    }
    $config = Get-Content -LiteralPath (Join-Path $install 'WPlayer\wplayer.runtimeconfig.json') -Raw | ConvertFrom-Json
    Assert (-not $config.runtimeOptions.includedFrameworks -and
        @($config.runtimeOptions.frameworks | Where-Object { $_.name -eq 'Microsoft.WindowsDesktop.App' -and $_.version -match '^10\.0\.' }).Count -eq 1) 'Installed WPlayer uses the shared .NET 10 Desktop Runtime'
    foreach ($name in @('coreclr.dll','hostfxr.dll','hostpolicy.dll','windowsdesktop-runtime-win-x64.exe')) {
        Assert (-not (Test-Path -LiteralPath (Join-Path $install "WPlayer\$name"))) "Runtime files are not copied into the app: $name"
    }
    Assert (-not @(Get-ChildItem -LiteralPath $install -Recurse -Filter 'windowsdesktop-runtime*' -ErrorAction SilentlyContinue).Count) 'The runtime installer is not left in the installation folder'
    Assert ((Get-ItemProperty $registryPath).InstallLocation -eq $install) 'Per-user uninstall entry points to the selected folder'
    Assert ((Get-ItemProperty $registryPath).DisplayName -eq 'WaveDsp Audio (WPlayer and WinSap)') 'Installed apps uses the exact requested Audio package name'
    $playerIcon = Join-Path $install "WPlayer\$($shellIcons['WPlayer'])"
    Assert ((Get-ItemProperty $registryPath).DisplayIcon -eq $playerIcon) 'Installed apps registration uses the packaged WPlayer icon'
    Add-Type -AssemblyName System.Drawing
    foreach ($executable in @($normal, (Join-Path $install 'Uninstall.exe'), (Join-Path $install 'WPlayer\wplayer.exe'))) {
        $icon = [Drawing.Icon]::ExtractAssociatedIcon($executable)
        try {
            $bitmap = $icon.ToBitmap()
            try {
                $color = $bitmap.GetPixel([int][Math]::Floor($bitmap.Width * 0.22), [int][Math]::Floor($bitmap.Height * 0.22))
                Assert ($color.A -gt 0 -and $color.G -gt $color.R -and $color.G -gt $color.B) "Executable embeds the new green upper-left ring quarter: $executable"
                $orange = $bitmap.GetPixel([int][Math]::Floor($bitmap.Width * 0.78), [int][Math]::Floor($bitmap.Height * 0.22))
                Assert ($orange.R -gt 200 -and $orange.R -gt $orange.G * 1.1 -and $orange.G -gt $orange.B * 1.2) "Executable embeds the approved orange upper-right quarter: $executable"
            }
            finally { $bitmap.Dispose() }
        }
        finally { $icon.Dispose() }
    }
    foreach ($app in @('WinSap','WPlayer')) {
        $link = Join-Path $desktop "$product - $app.lnk"
        Assert (Test-Path -LiteralPath $link) "$app desktop shortcut exists"
        $shortcut = [InstallerWindows]::ReadShortcut($link)
        $exe = if ($app -eq 'WinSap') { 'winsap.exe' } else { 'wplayer.exe' }
        Assert ($shortcut.Target -eq (Join-Path $install "$app\$exe")) "$app shortcut targets the installed binary: $($shortcut.Target)"
        Assert ($shortcut.WorkingDirectory -eq (Join-Path $install $app)) "$app shortcut has the correct working directory"
        Assert (Test-Path -LiteralPath (Join-Path $programs "$product\$app.lnk")) "$app Start menu shortcut exists"
        $appIcon = Join-Path $install "$app\$($shellIcons[$app])"
        Assert ($shortcut.Icon -eq $appIcon -and $shortcut.IconIndex -eq 0) "$app desktop shortcut explicitly uses its packaged icon"
        Assert ((Get-FileHash $appIcon).Hash -eq (Get-FileHash (Join-Path $install "$app\$($app.ToLowerInvariant()).ico")).Hash) "$app content-hashed and legacy icon files match"
        $startShortcut = [InstallerWindows]::ReadShortcut((Join-Path $programs "$product\$app.lnk"))
        Assert ($startShortcut.Icon -eq $appIcon -and $startShortcut.IconIndex -eq 0) "$app Start menu shortcut explicitly uses its packaged icon"
        $legacy = Join-Path $testRoot "legacy-$app.lnk"
        Assert (([InstallerWindows]::ReadShortcut($legacy)).Icon -eq (Join-Path $install "$app\$($app.ToLowerInvariant()).ico")) 'Upgrade does not rewrite user-managed legacy pins'
        [InstallerWindows]::SetShortcutIcon($legacy, $appIcon)
        foreach ($path in @($link, $legacy)) {
            $end = [DateTime]::UtcNow.AddSeconds(10)
            do {
                $color = Get-ShellQuarter $path $app
                $orange = $color.R -gt 200 -and $color.R -gt $color.G * 1.1 -and $color.G -gt $color.B * 1.2
                if (-not $orange) { Start-Sleep -Milliseconds 100 }
            } while (-not $orange -and [DateTime]::UtcNow -lt $end)
            Assert $orange "$app new desktop shortcut or refreshed legacy pin resolves orange instead of cached yellow: $path"
        }
        if ($app -eq 'WinSap') {
            $icon = [Drawing.Icon]::ExtractAssociatedIcon((Join-Path $install "$app\$exe"))
            try {
                $bitmap = $icon.ToBitmap()
                try {
                    $color = $bitmap.GetPixel([int][Math]::Floor($bitmap.Width * 0.1), [int][Math]::Floor($bitmap.Height * 0.1))
                    Assert ($color.A -gt 200 -and $color.G -gt $color.R -and $color.G -gt $color.B) 'Installed WinSap embeds the green corner of its square frame'
                    $orange = $bitmap.GetPixel([int][Math]::Floor($bitmap.Width * 0.91), [int][Math]::Floor($bitmap.Height * 0.25))
                    Assert ($orange.R -gt 200 -and $orange.R -gt $orange.G * 1.1 -and $orange.G -gt $orange.B * 1.2) 'Installed WinSap embeds the approved orange upper-right frame'
                }
                finally { $bitmap.Dispose() }
            }
            finally { $icon.Dispose() }
        }
    }
    $lockedPath = Join-Path $install 'WPlayer\wplayer_native.dll'
    $locked = [IO.File]::Open($lockedPath, [IO.FileMode]::Open, [IO.FileAccess]::Read, [IO.FileShare]::Read)
    try { Run-Setup $normal "$setupRuntimeOption/S /CURRENTUSER /D=$install" 1618 }
    finally { $locked.Dispose() }
    Assert ((Get-FileHash $lockedPath).Hash -eq ($manifest.Files | Where-Object Path -eq 'WPlayer\wplayer_native.dll').SHA256) 'A blocked upgrade leaves the installed native binary unchanged'
    Smoke-App (Join-Path $install 'WPlayer\wplayer.exe')
    Smoke-App (Join-Path $install 'WinSap\winsap.exe')
    $keep = Join-Path $install 'WPlayer\keep-user-file.txt'
    [IO.File]::WriteAllText($keep, 'This user-added file must survive uninstall.')
    Remove-Item -LiteralPath (Join-Path $install 'WinSap\THIRD_PARTY_NOTICES.md')
    $userSettings = Get-UserSettingsState
    Uninstall-Test
    Assert ((Get-UserSettingsState) -ceq $userSettings) 'Uninstall leaves .wplayer, .wvista and all WinSap settings registry values unchanged'
    Assert (-not (Test-Path -LiteralPath $playerIcon)) 'Uninstall removes the packaged WPlayer icon'
    Assert (-not (Test-Path -LiteralPath (Join-Path $install 'WPlayer\wplayer.dll'))) 'Uninstall removes the WPlayer assemblies'
    if ($hasMachineRuntime) { Assert (Test-DesktopRuntime $machineRuntimeRoot) 'Uninstall leaves the shared .NET runtime installed' }
    Assert (-not (Test-Path -LiteralPath (Join-Path $install 'WinSap\winsap.ico'))) 'Uninstall removes the packaged WinSap icon'
    Assert (-not (Test-Path -LiteralPath (Join-Path $install "WinSap\$($shellIcons['WinSap'])"))) 'Uninstall removes the content-hashed WinSap icon'
    Assert ((Get-Content -LiteralPath $keep -Raw) -eq 'This user-added file must survive uninstall.') 'Uninstall preserves user-added files'
    Assert (-not (Test-Path $registryPath)) 'Uninstall removes its per-user registration'
    foreach ($app in @('WinSap','WPlayer')) {
        Assert (-not (Test-Path -LiteralPath (Join-Path $desktop "$product - $app.lnk"))) 'Uninstall removes its desktop shortcuts'
        $exe = if ($app -eq 'WinSap') { 'winsap.exe' } else { 'wplayer.exe' }
        Assert (-not (Test-Path -LiteralPath (Join-Path $install "$app\$exe"))) 'Uninstall removes the installed application binaries'
    }
    Assert (-not (Test-Path -LiteralPath (Join-Path $programs $product))) 'Uninstall removes its Start menu folder'
    Write-Output "PASS: $assertions installer assertions, including prerequisite-free GUI, shortcuts, shared .NET 10 startup, blocked upgrade and safe uninstall."
}
finally {
    foreach ($process in $ownProcesses) {
        if (-not $process.HasExited) { Stop-Process -Id $process.Id }
    }
    if (Test-Path -LiteralPath (Join-Path $install 'Uninstall.exe')) { Uninstall-Test }
    Write-Output "Installer-test artifacts: $testRoot"
}
