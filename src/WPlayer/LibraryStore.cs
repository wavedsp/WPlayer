using System.IO;
using System.Text.Json;

namespace WPlayer;

public sealed class LibraryStore
{
    private static readonly JsonSerializerOptions JsonOptions = new() { WriteIndented = true };

    public string Root { get; }
    public List<string> Warnings { get; } = [];

    public LibraryStore(string root)
    {
        Root = Path.GetFullPath(root);
        Directory.CreateDirectory(Root);
    }

    public IReadOnlyList<Playlist> LoadPlaylists(IReadOnlyList<Guid>? order = null)
    {
        var playlists = new List<Playlist>();
        var ids = new HashSet<Guid>();
        foreach (string file in Directory.EnumerateFiles(Root, "*.playlist.json").Order(StringComparer.OrdinalIgnoreCase)) {
            try {
                var playlist = JsonSerializer.Deserialize<Playlist>(File.ReadAllText(file), JsonOptions)
                    ?? throw new InvalidDataException("The playlist is empty.");
                if (playlist.Id == Guid.Empty || string.IsNullOrWhiteSpace(playlist.Name) ||
                    playlist.Tracks is null || !string.Equals(Path.GetFileName(file), $"{playlist.Id:N}.playlist.json",
                        StringComparison.OrdinalIgnoreCase) || !ids.Add(playlist.Id)) {
                    throw new InvalidDataException("The playlist identity, name, or track list is invalid.");
                }
                var trackIds = new HashSet<Guid>();
                foreach (Track track in playlist.Tracks) {
                    if (track is null || track.Id == Guid.Empty || !trackIds.Add(track.Id) ||
                        !Path.IsPathFullyQualified(track.FilePath) || !AudioFiles.IsSupported(track.FilePath) ||
                        !double.IsFinite(track.DurationSeconds) || track.DurationSeconds < 0) {
                        throw new InvalidDataException("The playlist contains an invalid track.");
                    }
                }
                playlist.Renumber();
                playlists.Add(playlist);
            }
            catch (Exception ex) when (ex is JsonException or IOException or UnauthorizedAccessException or ArgumentException) {
                Warnings.Add($"{Path.GetFileName(file)}: {ex.Message}");
            }
        }
        return playlists.OrderBy(p => order is not null && order.Contains(p.Id)
                ? Enumerable.Range(0, order.Count).First(i => order[i] == p.Id) : int.MaxValue)
            .ThenBy(p => p.Name, StringComparer.CurrentCultureIgnoreCase).ToList();
    }

    public PlayerSettings LoadSettings()
    {
        string path = Path.Combine(Root, "settings.json");
        if (!File.Exists(path)) {
            return new PlayerSettings();
        }
        try {
            var settings = JsonSerializer.Deserialize<PlayerSettings>(File.ReadAllText(path), JsonOptions)
                ?? throw new InvalidDataException("Settings are empty.");
            settings.Validate();
            return settings;
        }
        catch (Exception ex) when (ex is JsonException or IOException or UnauthorizedAccessException) {
            string backup = path + $".invalid-{Guid.NewGuid():N}.bak";
            File.Copy(path, backup);
            Warnings.Add($"settings.json: {ex.Message}\nDefault settings are in use. The original is preserved at {backup}.");
            return new PlayerSettings();
        }
    }

    public void Save(Playlist playlist)
    {
        WriteAtomic(PlaylistPath(playlist.Id), playlist);
    }

    public void SaveSettings(PlayerSettings settings)
    {
        settings.Validate();
        WriteAtomic(Path.Combine(Root, "settings.json"), settings);
    }

    public void Delete(Playlist playlist)
    {
        File.Delete(PlaylistPath(playlist.Id));
    }

    private string PlaylistPath(Guid id) => Path.Combine(Root, $"{id:N}.playlist.json");

    private static void WriteAtomic<T>(string path, T value)
    {
        string temporary = path + $".{Guid.NewGuid():N}.tmp";
        try {
            using (var stream = new FileStream(temporary, FileMode.CreateNew, FileAccess.Write, FileShare.None)) {
                JsonSerializer.Serialize(stream, value, JsonOptions);
                stream.Flush(true);
            }
            File.Move(temporary, path, true);
        }
        finally {
            if (File.Exists(temporary)) {
                File.Delete(temporary);
            }
        }
    }
}
