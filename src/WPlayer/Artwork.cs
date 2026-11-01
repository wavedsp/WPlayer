using System.IO;
using System.Runtime.InteropServices;
using System.Windows;
using System.Windows.Interop;
using System.Windows.Media.Imaging;

namespace WPlayer;

public sealed record ArtworkResult(BitmapSource? Image, string? Warning = null);

public static class Artwork
{
    private static readonly SemaphoreSlim gate = new(1, 1);

    public static async Task<ArtworkResult> LoadAsync(string path, CancellationToken token = default)
    {
        if (AudioFiles.IsRaw(path)) return new(null);
        await gate.WaitAsync(token);
        try {
            var completion = new TaskCompletionSource<ArtworkResult>(TaskCreationOptions.RunContinuationsAsynchronously);
            var thread = new Thread(() => {
                try {
                    token.ThrowIfCancellationRequested();
                    ArtworkResult result = Read(path);
                    token.ThrowIfCancellationRequested();
                    completion.SetResult(result);
                }
                catch (OperationCanceledException) { completion.SetCanceled(token); }
                catch (Exception ex) when (ex is COMException or IOException or InvalidDataException or UnauthorizedAccessException or ArgumentException or
                    NotSupportedException or InvalidOperationException or TagLib.CorruptFileException or TagLib.UnsupportedFormatException) {
                    completion.SetResult(new(null, $"Artwork could not be read: {ex.Message}"));
                }
                catch (Exception ex) { completion.SetException(ex); }
            }) { IsBackground = true, Name = "WPlayer artwork" };
            thread.SetApartmentState(ApartmentState.STA);
            thread.Start();
            return await completion.Task;
        }
        finally { gate.Release(); }
    }

    private static ArtworkResult Read(string path)
    {
        byte[]? embedded;
        using (TagLib.File file = TagLib.File.Create(path)) {
            TagLib.IPicture? picture = file.Tag.Pictures.FirstOrDefault(p => p.Type == TagLib.PictureType.FrontCover)
                ?? file.Tag.Pictures.FirstOrDefault();
            embedded = picture?.Data.Data;
        }
        if (embedded is not null) {
            if (embedded.Length > 8 * 1024 * 1024) throw new InvalidDataException("Embedded artwork exceeds the 8 MiB limit.");
            using var stream = new MemoryStream(embedded, writable: false);
            BitmapDecoder decoder = BitmapDecoder.Create(stream, BitmapCreateOptions.DelayCreation, BitmapCacheOption.None);
            if (decoder.Frames[0].PixelWidth > 4096 || decoder.Frames[0].PixelHeight > 4096) {
                throw new InvalidDataException("Embedded artwork exceeds the 4096-pixel dimension limit.");
            }
            stream.Position = 0;
            var image = new BitmapImage();
            image.BeginInit();
            image.CacheOption = BitmapCacheOption.OnLoad;
            image.DecodePixelWidth = Math.Min(512, decoder.Frames[0].PixelWidth);
            image.StreamSource = stream;
            image.EndInit();
            image.Freeze();
            return new(image);
        }
        Guid iid = typeof(IShellItemImageFactory).GUID;
        Marshal.ThrowExceptionForHR(SHCreateItemFromParsingName(path, IntPtr.Zero, ref iid, out var item));
        IntPtr bitmap = IntPtr.Zero;
        try {
            int result = item.GetImage(new Size { Width = 512, Height = 512 }, 0x08 | 0x01, out bitmap);
            // THUMBNAILONLY intentionally fails when the file has no cover; never substitute a file icon.
            if (result == unchecked((int)0x80004005) || result == unchecked((int)0x8004B200)) return new(null);
            Marshal.ThrowExceptionForHR(result);
            var image = Imaging.CreateBitmapSourceFromHBitmap(bitmap, IntPtr.Zero, Int32Rect.Empty, BitmapSizeOptions.FromEmptyOptions());
            image.Freeze();
            return new(image);
        }
        finally {
            if (bitmap != IntPtr.Zero) DeleteObject(bitmap);
            Marshal.ReleaseComObject(item);
        }
    }

    [StructLayout(LayoutKind.Sequential)]
    private struct Size { public int Width; public int Height; }

    [ComImport, Guid("BCC18B79-BA16-442F-80C4-8A59C30C463B"), InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
    private interface IShellItemImageFactory
    {
        [PreserveSig] int GetImage(Size size, uint flags, out IntPtr bitmap);
    }

    [DllImport("shell32.dll", CharSet = CharSet.Unicode, PreserveSig = true)]
    private static extern int SHCreateItemFromParsingName(string path, IntPtr binding, ref Guid iid,
        [MarshalAs(UnmanagedType.Interface)] out IShellItemImageFactory item);
    [DllImport("gdi32.dll")]
    [return: MarshalAs(UnmanagedType.Bool)]
    private static extern bool DeleteObject(IntPtr value);
}
