using System.Collections.ObjectModel;
using System.ComponentModel;
using System.IO;
using System.Runtime.CompilerServices;
using System.Text.Json.Serialization;

namespace WPlayer;

public abstract class ObservableObject : INotifyPropertyChanged
{
    public event PropertyChangedEventHandler? PropertyChanged;

    protected void Changed([CallerMemberName] string? name = null)
    {
        PropertyChanged?.Invoke(this, new PropertyChangedEventArgs(name));
    }

    protected bool Set<T>(ref T field, T value, [CallerMemberName] string? name = null)
    {
        if (EqualityComparer<T>.Default.Equals(field, value)) {
            return false;
        }
        field = value;
        Changed(name);
        return true;
    }
}

public sealed class Track : ObservableObject
{
    private int sequence;
    private string title = "";
    private string artist = "";
    private string album = "";
    private double durationSeconds;
    private int sampleRate;
    private int channels;
    private int bitsPerSample;
    private long size;
    private string issue = "";
    private bool isPlaying;
    private string filePath = "";

    public Guid Id { get; set; } = Guid.NewGuid();
    public string FilePath {
        get => filePath;
        set {
            if (Set(ref filePath, value)) {
                Changed(nameof(FileName));
                Changed(nameof(Format));
                Changed(nameof(IsRaw));
            }
        }
    }
    [JsonIgnore] public string FileName => Path.GetFileName(FilePath);
    [JsonIgnore] public string Format => Path.GetExtension(FilePath).TrimStart('.').ToUpperInvariant();
    [JsonIgnore] public bool IsRaw => AudioFiles.IsRaw(FilePath);
    [JsonIgnore] public int Sequence { get => sequence; set => Set(ref sequence, value); }
    public string Title { get => title; set => Set(ref title, value); }
    public string Artist { get => artist; set => Set(ref artist, value); }
    public string Album { get => album; set => Set(ref album, value); }
    public double DurationSeconds {
        get => durationSeconds;
        set {
            if (Set(ref durationSeconds, value)) {
                Changed(nameof(DurationText));
            }
        }
    }
    public int SampleRate { get => sampleRate; set => Set(ref sampleRate, value); }
    public int Channels { get => channels; set => Set(ref channels, value); }
    public int BitsPerSample { get => bitsPerSample; set => Set(ref bitsPerSample, value); }
    public long Size { get => size; set => Set(ref size, value); }
    [JsonIgnore] public string Issue { get => issue; set => Set(ref issue, value); }
    [JsonIgnore] public bool IsPlaying { get => isPlaying; set => Set(ref isPlaying, value); }
    [JsonIgnore] public string DurationText => DurationSeconds > 0 ? TimeText.Format(DurationSeconds) : "--:--";
}

public sealed class Playlist : ObservableObject
{
    private string name = "";

    public Guid Id { get; set; } = Guid.NewGuid();
    public string Name { get => name; set => Set(ref name, value); }
    public ObservableCollection<Track> Tracks { get; set; } = [];
    [JsonIgnore] public string Summary => $"{Tracks.Count} file{(Tracks.Count == 1 ? "" : "s")}";

    public void Renumber()
    {
        for (int i = 0; i < Tracks.Count; i++) {
            Tracks[i].Sequence = i + 1;
        }
        Changed(nameof(Summary));
    }
}

public enum PlaybackMode
{
    InOrder,
    ListLoop,
    Shuffle,
    Random,
    RepeatOne,
    SingleFile
}

// The last selected track of a playlist and, if it was playing, where playback stopped.
public sealed class PlaylistMemory
{
    public Guid Playlist { get; set; }
    public Guid Track { get; set; }
    public double Position { get; set; }
}

public enum AppTheme { System, Light, Dark }
public enum AccentScheme { Blue, Green, Red, Purple, Grey }

public sealed class PlayerSettings
{
    public int RawSampleRate { get; set; } = 16000;
    public int RawChannels { get; set; } = 1;
    public int RawBitsPerSample { get; set; } = 16;
    public double Volume { get; set; } = 0.75;
    public PlaybackMode Mode { get; set; }
    public Guid? SelectedPlaylist { get; set; }
    public Guid? LastPlayedPlaylist { get; set; }
    public Guid? LastPlayedTrack { get; set; }
    public List<Guid> PlaylistOrder { get; set; } = [];
    public string WinsapPath { get; set; } = "";
    public AppTheme Theme { get; set; } = AppTheme.System;
    public AccentScheme Accent { get; set; } = AccentScheme.Blue;
    public bool InfoExpanded { get; set; } = true;
    public bool ShowLyrics { get; set; } = true;
    public WindowLayout? Layout { get; set; }
    public List<PlaylistMemory> PlaylistMemory { get; set; } = [];

    public const int MaxPlaylistMemory = 200;

    public PlaylistMemory? Recall(Guid playlist) => PlaylistMemory.FirstOrDefault(m => m.Playlist == playlist);

    // Most recently used first; the oldest entries beyond MaxPlaylistMemory are dropped.
    public void Remember(Guid playlist, Guid track, double position = 0)
    {
        PlaylistMemory.RemoveAll(m => m.Playlist == playlist);
        PlaylistMemory.Insert(0, new() { Playlist = playlist, Track = track,
            Position = double.IsFinite(position) ? Math.Max(0, position) : 0 });
        if (PlaylistMemory.Count > MaxPlaylistMemory) PlaylistMemory.RemoveRange(MaxPlaylistMemory, PlaylistMemory.Count - MaxPlaylistMemory);
    }

    public void Forget(Guid playlist) => PlaylistMemory.RemoveAll(m => m.Playlist == playlist);

    public void Validate()
    {
        if (RawSampleRate is < 8000 or > 192000 ||
            RawChannels is < 1 or > 2 || RawBitsPerSample is not (8 or 16 or 24 or 32) ||
            !double.IsFinite(Volume) || Volume is < 0 or > 1 || !Enum.IsDefined(Mode) ||
            !Enum.IsDefined(Theme) || !Enum.IsDefined(Accent) || PlaylistOrder is null ||
            PlaylistOrder.Any(id => id == Guid.Empty) || PlaylistOrder.Distinct().Count() != PlaylistOrder.Count ||
            PlaylistMemory is null || PlaylistMemory.Any(m => m is null || m.Playlist == Guid.Empty || m.Track == Guid.Empty ||
                !double.IsFinite(m.Position)) || PlaylistMemory.DistinctBy(m => m.Playlist).Count() != PlaylistMemory.Count) {
            throw new InvalidDataException("Invalid player settings. Check settings.json in the WPlayer library.");
        }
        foreach (PlaylistMemory memory in PlaylistMemory) memory.Position = Math.Max(0, memory.Position);
        if (PlaylistMemory.Count > MaxPlaylistMemory) PlaylistMemory.RemoveRange(MaxPlaylistMemory, PlaylistMemory.Count - MaxPlaylistMemory);
        Layout?.Validate();
    }
}

public static class AudioFiles
{
    public const string Filter = "Audio files (*.raw;*.pcm;*.wav;*.mp3;*.wma)|*.raw;*.pcm;*.wav;*.mp3;*.wma";
    public static bool IsRaw(string path) => Path.GetExtension(path).Equals(".raw", StringComparison.OrdinalIgnoreCase) ||
        Path.GetExtension(path).Equals(".pcm", StringComparison.OrdinalIgnoreCase);
    public static bool IsSupported(string path) => IsRaw(path) ||
        new[] { ".wav", ".mp3", ".wma" }.Contains(Path.GetExtension(path), StringComparer.OrdinalIgnoreCase);
}

public static class TimeText
{
    public static string Format(double seconds)
    {
        var time = TimeSpan.FromSeconds(Math.Max(0, double.IsFinite(seconds) ? seconds : 0));
        return time.TotalHours >= 1
            ? $"{(int)time.TotalHours}:{time.Minutes:00}:{time.Seconds:00}"
            : $"{(int)time.TotalMinutes}:{time.Seconds:00}";
    }
}
