using System.IO;
using System.Windows;
using System.Windows.Controls;

namespace WPlayer;

public partial class MainWindow
{
    internal Func<ISongLookup> SongLookupFactory { get; set; } = () => new OnlineSongLookup();
    private bool editingFiles;
    private Track? propertyFetchTrack;
    private TaskCompletionSource? fileEditCompletion;
    public bool CanEditFiles => !editingFiles && FileGrid is not null && FileGrid.SelectedItems.Count > 0;

    private void EditFiles_Click(object sender, RoutedEventArgs e)
    {
        Track[] tracks = FileGrid.SelectedItems.Cast<Track>().ToArray();
        if (tracks.Length == 0 || editingFiles) return;
        bool closesPlayback = playback.Current is { } current && tracks.Any(t =>
            string.Equals(t.FilePath, current.FilePath, StringComparison.OrdinalIgnoreCase));
        new FilePropertiesDialog(tracks, closesPlayback, edit => EditFilesAsync(tracks, edit)) {
            Owner = this, Icon = Icon
        }.ShowDialog();
    }

    private void FetchProperty_Click(object sender, RoutedEventArgs e)
    {
        if ((propertyFetchTrack ?? SelectedTrack) is not { } track || editingFiles) return;
        new FetchPropertiesDialog(track, SongLookupFactory(), (edit, token) => EditFilesAsync([track], edit, token)) {
            Owner = this, Icon = Icon
        }.ShowDialog();
    }

    private void FileMenu_Opening(object sender, ContextMenuEventArgs e) =>
        propertyFetchTrack = FindParent<DataGridRow>(e.OriginalSource as DependencyObject)?.Item as Track;

    private void FetchPlaylist_Click(object sender, RoutedEventArgs e)
    {
        if (SelectedPlaylist is not { } playlist || editingFiles) return;
        new PlaylistFetchDialog(playlist.Tracks.ToArray(), SongLookupFactory(),
            (track, edit, token) => EditFilesAsync([track], edit, token)) { Owner = this, Icon = Icon }.ShowDialog();
    }

    internal async Task EditFilesAsync(IReadOnlyList<Track> tracks, MetadataEdit edit, CancellationToken token = default)
    {
        token.ThrowIfCancellationRequested();
        if (editingFiles) throw new InvalidOperationException("Another file edit is already running.");
        var paths = tracks.Select(t => t.FilePath).ToHashSet(StringComparer.OrdinalIgnoreCase);
        editingFiles = true;
        fileEditCompletion = new(TaskCreationOptions.RunContinuationsAsynchronously);
        Changed(nameof(CanEditFiles));
        using var cancellation = CancellationTokenSource.CreateLinkedTokenSource(token, lifetime.Token);
        try {
            if (playback.Current is { } current && paths.Contains(current.FilePath)) {
                await playback.CloseAsync();
                playingPlaylist = null;
                UpdatePlayback();
            }
            artworkCancellation?.Cancel();
            lyricsCancellation?.Cancel();
            await Task.WhenAll(ArtworkLoading, LyricsLoading);
            Status = $"Saving properties for {paths.Count} file(s)...";
            FileEditResult result = await AudioFileEditor.ApplyAsync(paths, edit, files => {
                var affected = Playlists.Where(p => p.Tracks.Any(t => paths.Contains(t.FilePath))).ToArray();
                var originals = affected.SelectMany(p => p.Tracks).Where(t => paths.Contains(t.FilePath))
                    .Select(t => (Track: t, t.FilePath, t.Title, t.Artist, t.Album, t.Size)).ToArray();
                foreach (var original in originals) {
                    EditedFile file = files.Single(f => string.Equals(f.OriginalPath, original.FilePath, StringComparison.OrdinalIgnoreCase));
                    original.Track.FilePath = file.FilePath;
                    original.Track.Size = file.Size;
                    if (edit.Title is not null) original.Track.Title = edit.Title;
                    if (edit.Artist is not null) original.Track.Artist = edit.Artist;
                    if (edit.Album is not null) original.Track.Album = edit.Album;
                }
                try {
                    foreach (Playlist playlist in affected) store.Save(playlist);
                }
                catch (Exception failure) when (failure is IOException or UnauthorizedAccessException) {
                    foreach (var original in originals) {
                        original.Track.FilePath = original.FilePath;
                        original.Track.Title = original.Title;
                        original.Track.Artist = original.Artist;
                        original.Track.Album = original.Album;
                        original.Track.Size = original.Size;
                    }
                    var errors = new List<string>();
                    foreach (Playlist playlist in affected) {
                        try { store.Save(playlist); }
                        catch (Exception ex) when (ex is IOException or UnauthorizedAccessException) {
                            errors.Add($"Could not restore playlist {playlist.Name}: {ex.Message}");
                        }
                    }
                    throw new IOException(failure.Message + (errors.Count > 0 ? "\n" + string.Join("\n", errors) : ""), failure);
                }
                return Task.CompletedTask;
            }, cancellation.Token);
            Status = $"Updated {result.Files.Count} audio file(s)";
            if (result.Warnings.Count > 0) {
                Status += "; temporary-file cleanup needs attention";
                MessageBox.Show(this, string.Join("\n", result.Warnings), "Edits saved - cleanup warning",
                    MessageBoxButton.OK, MessageBoxImage.Warning);
            }
        }
        catch (Exception ex) when (ex is IOException or InvalidDataException or UnauthorizedAccessException or
            InvalidOperationException or NotSupportedException or ArgumentException or System.Runtime.InteropServices.COMException) {
            Status = "File editing failed: " + ex.Message;
            throw;
        }
        finally {
            editingFiles = false;
            fileEditCompletion?.TrySetResult();
            fileEditCompletion = null;
            Changed(nameof(CanEditFiles));
            RefreshInfo();
            Changed(nameof(NowPlaying));
            ArtworkLoading = LoadArtworkAsync(SelectedTrack);
            LyricsLoading = LoadLyricsAsync(SelectedTrack);
        }
    }
}
