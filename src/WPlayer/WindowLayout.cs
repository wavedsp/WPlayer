using System.ComponentModel;
using System.IO;
using System.Runtime.InteropServices;
using System.Windows;
using System.Windows.Interop;

namespace WPlayer;

public sealed class WindowLayout
{
    public int Left { get; set; }
    public int Top { get; set; }
    public int Width { get; set; }
    public int Height { get; set; }
    public bool Maximized { get; set; }
    public double PlaylistWidth { get; set; } = 235;
    public double FilePanelFraction { get; set; } = 0.6;

    internal void Validate()
    {
        if (Width is < 1 or > 100000 || Height is < 1 or > 100000 ||
            (long)Left + Width > int.MaxValue || (long)Top + Height > int.MaxValue ||
            !double.IsFinite(PlaylistWidth) || PlaylistWidth is < 170 or > 440 ||
            !double.IsFinite(FilePanelFraction) || FilePanelFraction is <= 0 or >= 1) {
            throw new InvalidDataException("Invalid saved window layout. Check settings.json in the WPlayer library.");
        }
    }

    internal static WindowLayout Capture(Window window, double playlistWidth, double filePanelFraction)
    {
        var placement = new Placement { Length = Marshal.SizeOf<Placement>() };
        if (!GetWindowPlacement(new WindowInteropHelper(window).Handle, ref placement)) {
            throw new Win32Exception(Marshal.GetLastWin32Error(), "Cannot save the WPlayer window position.");
        }
        return new WindowLayout {
            Left = placement.Normal.Left,
            Top = placement.Normal.Top,
            Width = placement.Normal.Right - placement.Normal.Left,
            Height = placement.Normal.Bottom - placement.Normal.Top,
            Maximized = window.WindowState == WindowState.Maximized || (placement.Flags & 2) != 0,
            PlaylistWidth = playlistWidth,
            FilePanelFraction = filePanelFraction
        };
    }

    internal void Restore(Window window)
    {
        Validate();
        var placement = new Placement {
            Length = Marshal.SizeOf<Placement>(),
            ShowCommand = Maximized ? 3 : 1,
            Normal = new NativeRect { Left = Left, Top = Top, Right = Left + Width, Bottom = Top + Height }
        };
        // Windows adjusts an off-screen normal rectangle if the saved monitor is no longer available.
        if (!SetWindowPlacement(new WindowInteropHelper(window).Handle, ref placement)) {
            throw new Win32Exception(Marshal.GetLastWin32Error(), "Cannot restore the WPlayer window position.");
        }
    }

    [StructLayout(LayoutKind.Sequential)]
    private struct NativePoint { public int X, Y; }

    [StructLayout(LayoutKind.Sequential)]
    private struct NativeRect { public int Left, Top, Right, Bottom; }

    [StructLayout(LayoutKind.Sequential)]
    private struct Placement
    {
        public int Length, Flags, ShowCommand;
        public NativePoint Minimum, Maximum;
        public NativeRect Normal;
    }

    [DllImport("user32.dll", SetLastError = true)]
    [return: MarshalAs(UnmanagedType.Bool)]
    private static extern bool GetWindowPlacement(IntPtr window, ref Placement placement);

    [DllImport("user32.dll", SetLastError = true)]
    [return: MarshalAs(UnmanagedType.Bool)]
    private static extern bool SetWindowPlacement(IntPtr window, ref Placement placement);
}
