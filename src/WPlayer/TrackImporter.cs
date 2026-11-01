using System.IO;
using System.Runtime.InteropServices;
using Microsoft.CSharp.RuntimeBinder;

namespace WPlayer;

public sealed record ImportResult(IReadOnlyList<Track> Tracks, IReadOnlyList<string> Warnings);

public static class TrackImporter
{
    // Shell automation can share RCWs across STA callers; release them only while holding this gate.
    private static readonly object ShellGate = new();

    public static Task<ImportResult> ImportAsync(IEnumerable<string> paths, IEnumerable<string> existing,
        PlayerSettings settings, CancellationToken token = default)
    {
        string[] input = paths.ToArray();
        var known = new HashSet<string>(existing, StringComparer.OrdinalIgnoreCase);
        var rawFormat = new PlayerSettings {
            RawSampleRate = settings.RawSampleRate,
            RawChannels = settings.RawChannels,
            RawBitsPerSample = settings.RawBitsPerSample
        };
        var completion = new TaskCompletionSource<ImportResult>(TaskCreationOptions.RunContinuationsAsynchronously);
        void Import()
        {
            var tracks = new List<Track>();
            var warnings = new List<string>();
            object? shell = null;
            try {
                Type? shellType = Type.GetTypeFromProgID("Shell.Application");
                if (shellType is not null) {
                    shell = Activator.CreateInstance(shellType);
                }
                foreach (string path in input) {
                    token.ThrowIfCancellationRequested();
                    try {
                        string fullPath = Path.GetFullPath(path);
                        if (!AudioFiles.IsSupported(fullPath)) {
                            warnings.Add($"{Path.GetFileName(path)}: unsupported file type.");
                            continue;
                        }
                        if (!known.Add(fullPath)) {
                            continue;
                        }
                        if (!File.Exists(fullPath)) {
                            warnings.Add($"{path}: file not found.");
                            continue;
                        }
                        var track = new Track { FilePath = fullPath };
                        PcmWave.ReadMetadata(track, rawFormat);
                        if (!track.IsRaw) {
                            try {
                                if (shell is not null) ReadShellMetadata(shell, track);
                                if (track.Format == "WAV") {
                                    using TagLib.File wave = TagLib.File.Create(track.FilePath, TagLib.ReadStyle.None);
                                    track.Title = wave.Tag.Title ?? track.Title;
                                    if (wave.Tag.Performers.Length > 0) track.Artist = string.Join("; ", wave.Tag.Performers);
                                    track.Album = wave.Tag.Album ?? track.Album;
                                }
                            }
                            catch (Exception ex) when (ex is COMException or RuntimeBinderException or FormatException or
                                OverflowException or TagLib.CorruptFileException or TagLib.UnsupportedFormatException) {
                                track.Issue = $"Some metadata could not be read: {ex.Message}";
                                warnings.Add($"{track.FileName}: {track.Issue}");
                            }
                        }
                        tracks.Add(track);
                    }
                    catch (Exception ex) when (ex is IOException or UnauthorizedAccessException or ArgumentException or
                        COMException or RuntimeBinderException or OverflowException) {
                        warnings.Add($"{Path.GetFileName(path)}: {ex.Message}");
                    }
                }
                completion.SetResult(new ImportResult(tracks, warnings));
            }
            catch (OperationCanceledException) {
                completion.SetCanceled(token);
            }
            catch (Exception ex) {
                completion.SetException(ex);
            }
            finally {
                if (shell is not null && Marshal.IsComObject(shell)) {
                    Marshal.ReleaseComObject(shell);
                }
            }
        }
        var thread = new Thread(() => {
            lock (ShellGate) Import();
        }) { IsBackground = true, Name = "WPlayer metadata" };
        thread.SetApartmentState(ApartmentState.STA);
        thread.Start();
        return completion.Task;
    }

    private static void ReadShellMetadata(object shell, Track track)
    {
        ReadShellItem(shell, track.FilePath, entry => {
            track.Title = Text(entry.ExtendedProperty("System.Title"));
            track.Artist = Text(entry.ExtendedProperty("System.Music.Artist"));
            track.Album = Text(entry.ExtendedProperty("System.Music.AlbumTitle"));
            double durationValue = Number(entry.ExtendedProperty("System.Media.Duration"));
            if (durationValue > 0) track.DurationSeconds = durationValue / 10000000;
            object? rate = entry.ExtendedProperty("System.Audio.SampleRate");
            object? channels = entry.ExtendedProperty("System.Audio.ChannelCount");
            object? bits = entry.ExtendedProperty("System.Audio.SampleSize");
            if (Number(rate) > 0) track.SampleRate = checked((int)Number(rate));
            if (Number(channels) > 0) track.Channels = checked((int)Number(channels));
            if (Number(bits) > 0) track.BitsPerSample = checked((int)Number(bits));
        });
    }

    internal static string ReadShellLyrics(string path)
    {
        lock (ShellGate) {
            Type shellType = Type.GetTypeFromProgID("Shell.Application")
                ?? throw new NotSupportedException("The Windows Shell metadata service is unavailable.");
            object shell = Activator.CreateInstance(shellType)
                ?? throw new InvalidOperationException("The Windows Shell metadata service could not start.");
            try {
                string lyrics = "";
                ReadShellItem(shell, path, entry => lyrics = Text(entry.ExtendedProperty("System.Music.Lyrics")));
                return lyrics;
            }
            finally {
                Marshal.ReleaseComObject(shell);
            }
        }
    }

    private static void ReadShellItem(object shell, string path, Action<dynamic> read)
    {
        object? folder = null;
        object? item = null;
        try {
            folder = ((dynamic)shell).NameSpace(Path.GetDirectoryName(path));
            if (folder is null) return;
            item = ((dynamic)folder).ParseName(Path.GetFileName(path));
            if (item is null) return;
            read(item);
        }
        finally {
            if (item is not null) Marshal.ReleaseComObject(item);
            if (folder is not null) Marshal.ReleaseComObject(folder);
        }
    }

    private static string Text(object? value) => value switch {
        string text => text,
        string[] texts => string.Join("; ", texts),
        _ => ""
    };

    private static double Number(object? value)
    {
        return double.TryParse(Convert.ToString(value, System.Globalization.CultureInfo.InvariantCulture),
            System.Globalization.NumberStyles.Float, System.Globalization.CultureInfo.InvariantCulture, out double number) &&
            double.IsFinite(number) ? number : 0;
    }
}
