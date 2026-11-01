using System.IO;
using System.Windows;
using System.Windows.Controls;

namespace WPlayer;

internal sealed class PlaylistFetchDialog : Window
{
    internal Button StartButton { get; } = new() { Content = "Fetch confident matches", MinWidth = 170 };
    internal TextBlock StatusText { get; } = new() { TextWrapping = TextWrapping.Wrap, Margin = new Thickness(0, 10, 0, 10) };
    internal ListBox Results { get; } = new();
    internal Task Fetching { get; private set; } = Task.CompletedTask;
    private readonly CancellationTokenSource cancellation = new();
    private bool busy, closeRequested;

    internal PlaylistFetchDialog(IReadOnlyList<Track> tracks, ISongLookup lookup,
        Func<Track, MetadataEdit, CancellationToken, Task> apply)
    {
        Title = "Fetch playlist properties";
        Width = 790; Height = 490; MinWidth = 580; MinHeight = 350;
        WindowStartupLocation = WindowStartupLocation.CenterOwner;
        ShowInTaskbar = false;
        SetResourceReference(StyleProperty, typeof(Window));
        var root = new DockPanel { Margin = new Thickness(18) };
        var top = new StackPanel();
        DockPanel.SetDock(top, Dock.Top); root.Children.Add(top);
        top.Children.Add(new TextBlock {
            Text = $"Look up {tracks.Count} file(s) in this playlist? This sends song names, artists and albums " +
                "to LRCLIB, with MusicBrainz / Cover Art Archive used for missing pictures; duration is compared locally. " +
                "Audio and full paths are never uploaded.\n\n" +
                "Only an unambiguous exact title/artist match within 3 seconds is saved. Known albums must also match. " +
                "Unknown artists and ambiguous results need individual review. File names, existing lyrics and artwork are preserved. " +
                "Saving the currently open file stops playback. Cancellation keeps completed files.",
            TextWrapping = TextWrapping.Wrap
        });
        top.Children.Add(StatusText);
        var bottom = new StackPanel { Orientation = Orientation.Horizontal, HorizontalAlignment = HorizontalAlignment.Right };
        DockPanel.SetDock(bottom, Dock.Bottom); root.Children.Add(bottom);
        var close = new Button { Content = "Close", MinWidth = 85 };
        close.Click += (_, _) => Close();
        bottom.Children.Add(close); bottom.Children.Add(StartButton);
        root.Children.Add(Results);
        Content = root;
        StartButton.Click += (_, _) => Fetching = RunAsync();
        Closing += (_, e) => {
            cancellation.Cancel();
            if (busy) { e.Cancel = true; closeRequested = true; StatusText.Text = "Cancelling; finishing any file commit already in progress..."; }
        };
        Closed += (_, _) => cancellation.Dispose();

        async Task RunAsync()
        {
            if (busy) return;
            busy = true; StartButton.IsEnabled = false;
            close.Content = "Cancel";
            int updated = 0, skipped = 0, errors = 0, pictureWarnings = 0;
            Results.Items.Clear();
            try {
                foreach (Track track in tracks.DistinctBy(t => t.FilePath, StringComparer.OrdinalIgnoreCase)) {
                    cancellation.Token.ThrowIfCancellationRequested();
                    StatusText.Text = $"Looking up {track.FileName}...";
                    try {
                        SongQuery query = SongQuery.FromTrack(track);
                        SongCandidate? song = SongMatching.Automatic(query, await lookup.SearchAsync(query, cancellation.Token));
                        if (song is null) { skipped++; Results.Items.Add($"{track.FileName}: skipped - no confident, unambiguous match. Use Fetch property to review."); continue; }
                        LyricsDocument existingLyrics = await Lyrics.LoadAsync(track.FilePath, cancellation.Token);
                        if (existingLyrics.Warning is not null) throw new IOException(existingLyrics.Warning);
                        var existingTags = track.IsRaw ? (Picture: false, Lyrics: false) : await Task.Run(() => {
                            using TagLib.File file = TagLib.File.Create(track.FilePath);
                            return (Picture: file.Tag.Pictures.Length > 0, Lyrics: !string.IsNullOrWhiteSpace(file.Tag.Lyrics));
                        }, cancellation.Token);
                        string? lyrics = !File.Exists(Path.ChangeExtension(track.FilePath, ".lrc")) &&
                            !existingTags.Lyrics && existingLyrics.Lines.Count == 0 && song.LyricsText.Length > 0 ? song.LyricsText : null;
                        byte[]? artwork = null;
                        string pictureNote = "";
                        if (!track.IsRaw) {
                            if (!existingTags.Picture) {
                                try {
                                    artwork = await lookup.GetCoverAsync(song, cancellation.Token);
                                    if (artwork is null) pictureNote = "; no exact cover available";
                                }
                                catch (Exception ex) when (FetchPropertiesDialog.IsExpectedError(ex)) {
                                    pictureNote = "; picture lookup failed: " + ex.Message;
                                }
                                catch (OperationCanceledException) when (!cancellation.IsCancellationRequested) {
                                    pictureNote = "; picture lookup timed out";
                                }
                            }
                        }
                        if (track.IsRaw && lyrics is null) { skipped++; Results.Items.Add($"{track.FileName}: skipped - RAW has no tags and no new lyrics were found."); continue; }
                        var edit = track.IsRaw ? new MetadataEdit(Lyrics: lyrics) :
                            new MetadataEdit(Title: song.Title, Artist: song.Artist, Album: song.Album, Lyrics: lyrics, Artwork: artwork);
                        await apply(track, edit, cancellation.Token);
                        updated++;
                        if (pictureNote.Length > 0) pictureWarnings++;
                        Results.Items.Add($"{track.FileName}: updated{pictureNote}");
                    }
                    catch (OperationCanceledException) when (!cancellation.IsCancellationRequested) {
                        errors++; Results.Items.Add($"{track.FileName}: lookup timed out.");
                    }
                    catch (Exception ex) when (FetchPropertiesDialog.IsExpectedError(ex) ||
                        ex is TagLib.CorruptFileException or TagLib.UnsupportedFormatException) {
                        errors++; Results.Items.Add($"{track.FileName}: failed - {ex.Message}");
                    }
                    Results.ScrollIntoView(Results.Items[^1]);
                    await Task.Delay(250, cancellation.Token);
                }
                StatusText.Text = $"{updated} updated, {skipped} skipped, {errors} failed; {pictureWarnings} picture warning(s). No files were renamed.";
            }
            catch (OperationCanceledException) {
                StatusText.Text = $"Cancelled: {updated} completed file(s) kept, {skipped} skipped, {errors} failed.";
            }
            finally {
                busy = false; close.Content = "Close";
                if (closeRequested) Close();
            }
        }
    }
}
