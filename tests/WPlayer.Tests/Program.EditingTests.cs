using System.Buffers.Binary;
using System.ComponentModel;
using System.IO;
using System.Reflection;
using System.Windows;
using System.Windows.Automation;
using System.Windows.Controls;
using System.Windows.Data;
using WPlayer;
using WPlayer.Tests;
using Track = WPlayer.Track;

internal static partial class Program
{
    private static byte[] AudioPayload(string path)
    {
        byte[] bytes = File.ReadAllBytes(path);
        switch (Path.GetExtension(path).ToLowerInvariant()) {
            case ".wav":
                for (int i = 12; i + 8 <= bytes.Length;) {
                    int length = checked((int)BinaryPrimitives.ReadUInt32LittleEndian(bytes.AsSpan(i + 4)));
                    if (bytes.AsSpan(i, 4).SequenceEqual("data"u8)) return bytes.AsSpan(i + 8, length).ToArray();
                    i += 8 + length + (length & 1);
                }
                throw new InvalidDataException("WAV data chunk not found.");
            case ".mp3":
                int start = bytes.AsSpan(0, 3).SequenceEqual("ID3"u8)
                    ? 10 + (bytes[6] << 21 | bytes[7] << 14 | bytes[8] << 7 | bytes[9]) : 0;
                int end = bytes.Length;
                if (bytes.AsSpan(end - 128, 3).SequenceEqual("TAG"u8)) end -= 128;
                return bytes.AsSpan(start, end - start).ToArray();
            case ".wma":
                int data = checked((int)BinaryPrimitives.ReadUInt64LittleEndian(bytes.AsSpan(16)));
                Check(new Guid(bytes.AsSpan(data, 16)) == new Guid("75B22636-668E-11CF-A6D9-00AA0062CE6C"),
                    "ASF audio preservation check locates the real data object");
                int size = checked((int)BinaryPrimitives.ReadUInt64LittleEndian(bytes.AsSpan(data + 16)));
                return bytes.AsSpan(data + 50, size - 50).ToArray();
            default:
                return bytes;
        }
    }

    private static async Task ExpectEditFailureAsync(Func<Task> action, string message)
    {
        bool failed = false;
        try { await action(); }
        catch (Exception ex) when (ex is IOException or InvalidDataException or InvalidOperationException or
            NotSupportedException or UnauthorizedAccessException or OperationCanceledException) {
            failed = true;
        }
        Check(failed, message);
    }

    private static async Task TestFileEditingAsync()
    {
        string folder = Path.Combine(root, "metadata edits");
        Directory.CreateDirectory(folder);
        var paths = new List<string>();
        var audio = new List<byte[]>();
        byte[] picture = Convert.FromBase64String("iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAQAAAC1HAwCAAAAC0lEQVR42mP8/x8AAwMCAO+aU1cAAAAASUVORK5CYII=");
        foreach (string original in new[] { stereo, mp3, wma }) {
            string path = Path.Combine(folder, "editable" + Path.GetExtension(original));
            File.Copy(original, path);
            audio.Add(AudioPayload(original));
            using (TagLib.File file = TagLib.File.Create(path)) {
                file.Tag.Title = "Original " + Path.GetExtension(original);
                file.Tag.Performers = ["Old artist"];
                file.Tag.Album = "Old album";
                file.Tag.Comment = "Preserve this unrelated comment";
                file.Tag.Lyrics = "Preserve embedded lyrics";
                file.Tag.Pictures = [new TagLib.Picture(new TagLib.ByteVector(picture)) {
                    Type = TagLib.PictureType.FrontCover, MimeType = "image/png"
                }];
                file.Save();
            }
            paths.Add(path);
        }
        int saves = 0;
        FileEditResult result = await AudioFileEditor.ApplyAsync(paths, new(Artist: "Shared artist", Album: "Shared album"),
            files => { saves++; Check(files.Count == 3, "Batch reports every edited file to persistence"); return Task.CompletedTask; });
        Check(saves == 1 && result.Warnings.Count == 0, "Batch invokes persistence once and cleans its backups");
        for (int i = 0; i < paths.Count; i++) {
            using TagLib.File file = TagLib.File.Create(paths[i]);
            Check(file.Tag.Title == "Original " + Path.GetExtension(paths[i]) &&
                file.Tag.Performers.SequenceEqual(["Shared artist"]) && file.Tag.Album == "Shared album",
                "Batch replaces Artist/Album without changing Title: " + Path.GetExtension(paths[i]));
            Check(file.Tag.Comment == "Preserve this unrelated comment" && file.Tag.Lyrics == "Preserve embedded lyrics",
                "Unrelated comments and lyrics survive metadata edits: " + Path.GetExtension(paths[i]));
            Check(file.Tag.Pictures.Length == 1 && file.Tag.Pictures[0].Data.Data.SequenceEqual(picture),
                "Embedded cover artwork survives metadata edits: " + Path.GetExtension(paths[i]));
            Check(AudioPayload(paths[i]).SequenceEqual(audio[i]),
                "Audio payload is byte-for-byte unchanged: " + Path.GetExtension(paths[i]));
        }
        ImportResult imported = await TrackImporter.ImportAsync(paths, [], new());
        foreach (Track track in imported.Tracks) {
            Check(track.Artist == "Shared artist" && track.Album == "Shared album",
                $"Saved {track.Format} tags are reimported correctly: artist={track.Artist}, album={track.Album}");
        }
        await AudioFileEditor.ApplyAsync([paths[0]], new(Title: "", Album: ""), _ => Task.CompletedTask);
        using (TagLib.File file = TagLib.File.Create(paths[0])) {
            Check(string.IsNullOrEmpty(file.Tag.Title) && string.IsNullOrEmpty(file.Tag.Album) &&
                file.Tag.Performers.SequenceEqual(["Shared artist"]), "Clearing WAV Title/Album preserves unchecked Artist");
        }
        await AudioFileEditor.ApplyAsync([paths[0]], new(Title: "\u97f3\u9891 title", Album: "\u4e13\u8f91 album"), _ => Task.CompletedTask);
        Track unicode = (await TrackImporter.ImportAsync([paths[0]], [], new())).Tracks.Single();
        Check(unicode.Title == "\u97f3\u9891 title" && unicode.Album == "\u4e13\u8f91 album",
            "Unicode WAV metadata survives saving and reimporting");

        await AudioFileEditor.ApplyAsync([paths[1]], new(Title: "Single title", Artist: ""), _ => Task.CompletedTask);
        using (TagLib.File file = TagLib.File.Create(paths[1])) {
            Check(file.Tag.Title == "Single title" && file.Tag.Performers.Length == 0 && file.Tag.Album == "Shared album",
                "Single Title edit and explicit Artist clearing preserve unchecked Album");
        }
        await ExpectEditFailureAsync(() => AudioFileEditor.ApplyAsync(paths, new(Title: "Batch forbidden"), _ => Task.CompletedTask),
            "Batch Title editing is rejected by the service, not just disabled in the UI");
        await ExpectEditFailureAsync(() => AudioFileEditor.ApplyAsync(paths, new(FileName: "Batch forbidden"), _ => Task.CompletedTask),
            "Batch file-name editing is rejected by the service");
        await ExpectEditFailureAsync(() => AudioFileEditor.ApplyAsync(paths, new(), _ => Task.CompletedTask), "No-field edits are rejected");
        await ExpectEditFailureAsync(() => AudioFileEditor.ApplyAsync([raw], new(Album: "No raw tags"), _ => Task.CompletedTask),
            "RAW embedded metadata is explicitly unsupported");
        foreach (string name in new[] { "..\\outside", "CON", "LPT1", "bad.", " bad " }) {
            await ExpectEditFailureAsync(() => AudioFileEditor.ApplyAsync([paths[1]], new(FileName: name), _ => Task.CompletedTask),
                "Unsafe or invalid file name rejected: " + name);
        }
        string collision = Path.Combine(folder, "collision.mp3");
        File.Copy(mp3, collision);
        byte[] collisionBytes = File.ReadAllBytes(collision);
        await ExpectEditFailureAsync(() => AudioFileEditor.ApplyAsync([paths[1]], new(FileName: "collision", Title: "Not saved"),
            _ => Task.CompletedTask), "Rename collision rejects the entire edit before changing tags");
        Check(File.ReadAllBytes(collision).SequenceEqual(collisionBytes), "Existing rename target is never overwritten");
        string lyricPath = Path.ChangeExtension(paths[1], ".lrc");
        File.WriteAllText(lyricPath, "[00:00.00]Sidecar survives rename");
        byte[] beforeRename = File.ReadAllBytes(paths[1]);
        string renamed = Path.Combine(folder, "Renamed \u97f3\u9891.mp3");
        await AudioFileEditor.ApplyAsync([paths[1]], new(FileName: "Renamed \u97f3\u9891"), _ => Task.CompletedTask);
        Check(!File.Exists(paths[1]) && File.ReadAllBytes(renamed).SequenceEqual(beforeRename),
            "Unicode file renaming preserves the entire original audio file");
        Check(File.ReadAllText(Path.ChangeExtension(renamed, ".lrc")) == File.ReadAllText(lyricPath),
            "Rename copies the matching LRC without deleting a potentially shared original");
        paths[1] = renamed;
        byte[][] originals = paths.Select(File.ReadAllBytes).ToArray();
        await ExpectEditFailureAsync(() => AudioFileEditor.ApplyAsync(paths, new(Artist: "Must roll back"),
            _ => throw new IOException("Injected persistence failure")), "Persistence failure rolls back the batch");
        Check(paths.Select((p, i) => File.ReadAllBytes(p).SequenceEqual(originals[i])).All(same => same),
            "Failed persistence restores every source file byte-for-byte");
        using (var locked = new FileStream(paths[2], FileMode.Open, FileAccess.Read, FileShare.Read)) {
            await ExpectEditFailureAsync(() => AudioFileEditor.ApplyAsync([paths[0], paths[2]],
                new(Artist: "Locked batch"), _ => throw new InvalidOperationException("Persistence must not run")),
                "Locked destination rejects the commit");
        }
        Check(File.ReadAllBytes(paths[0]).SequenceEqual(originals[0]) && File.ReadAllBytes(paths[2]).SequenceEqual(originals[2]),
            "Late commit failure rolls back previously replaced files");
        File.SetAttributes(paths[2], File.GetAttributes(paths[2]) | FileAttributes.ReadOnly);
        try {
            await ExpectEditFailureAsync(() => AudioFileEditor.ApplyAsync(paths, new(Album: "Read-only"),
                _ => Task.CompletedTask), "Read-only files fail preflight without partial batch changes");
        }
        finally { File.SetAttributes(paths[2], FileAttributes.Normal); }
        string corrupt = Path.Combine(folder, "corrupt.mp3");
        File.WriteAllText(corrupt, "not an MP3 file");
        await ExpectEditFailureAsync(() => AudioFileEditor.ApplyAsync([paths[0], corrupt], new(Artist: "Corrupt batch"),
            _ => Task.CompletedTask), "Corrupt media fails staging before any originals are replaced");
        Check(File.ReadAllBytes(paths[0]).SequenceEqual(originals[0]), "Earlier staged file stays unchanged after later corrupt media");
        await ExpectEditFailureAsync(() => AudioFileEditor.ApplyAsync(paths, new(Album: "Cancelled"),
            _ => Task.CompletedTask, new CancellationToken(canceled: true)), "Cancelled staging preserves original files");
        await ExpectEditFailureAsync(() => AudioFileEditor.ApplyAsync([paths[1]], new(FileName: "Rollback name", Title: "Rollback title"),
            _ => throw new IOException("Injected save failure after rename")), "Combined rename/tag edit rolls back on persistence failure");
        Check(File.ReadAllBytes(paths[1]).SequenceEqual(originals[1]) &&
            !File.Exists(Path.Combine(folder, "Rollback name.mp3")) && !File.Exists(Path.Combine(folder, "Rollback name.lrc")),
            "Rollback restores name/tags and removes only the newly copied sidecar");
        Check(!Directory.EnumerateFiles(folder).Any(p => Path.GetFileName(p).Contains(".wplayer-", StringComparison.Ordinal)),
            "Success, cancellation and failed edits leave no staging files or recovery backups");
        string rawCopy = Path.Combine(folder, "raw original.pcm");
        File.Copy(raw, rawCopy);
        byte[] rawBytes = File.ReadAllBytes(rawCopy);
        await AudioFileEditor.ApplyAsync([rawCopy], new(FileName: "raw renamed"), _ => Task.CompletedTask);
        string rawRenamed = Path.Combine(folder, "raw renamed.pcm");
        Check(!File.Exists(rawCopy) && File.ReadAllBytes(rawRenamed).SequenceEqual(rawBytes), "RAW renaming preserves every sample byte and the extension");
        await AudioFileEditor.ApplyAsync([rawRenamed], new(FileName: "RAW RENAMED"), _ => Task.CompletedTask);
        Check(Directory.EnumerateFiles(folder).Any(p => Path.GetFileName(p) == "RAW RENAMED.pcm"),
            "Case-only filename changes are supported");
        await Task.WhenAll(Enumerable.Range(0, 8).Select(async _ => {
            Task<ImportResult> metadata = TrackImporter.ImportAsync([mp3, wma], [], new());
            Task<LyricsDocument> lyrics = Lyrics.LoadAsync(mp3);
            ImportResult read = await metadata;
            LyricsDocument words = await lyrics;
            Check(read.Tracks.Count == 2 && read.Warnings.Count == 0 && words.Warning is null,
                "Concurrent Shell metadata import and lyrics loading do not release another caller's COM objects");
        }));
        Console.WriteLine("WAV/MP3/WMA tag editing, unchanged audio payloads, renames, batch restrictions and rollback passed.");
    }

    private static DragEventArgs DropEvent(FrameworkElement row, IDataObject data, RoutedEvent routedEvent, double y)
    {
        var args = (DragEventArgs)Activator.CreateInstance(typeof(DragEventArgs),
            BindingFlags.NonPublic | BindingFlags.Instance, null,
            [data, (DragDropKeyStates)0, DragDropEffects.Move | DragDropEffects.Copy, row, new Point(12, y)], null)!;
        args.RoutedEvent = routedEvent;
        return args;
    }

    private static void DropInternal(MainWindow window, FrameworkElement row, Playlist? source, object moving, double y = 1)
    {
        var data = new DataObject(MainWindow.ReorderFormat, new MainWindow.ReorderDrag(window, source, moving));
        DragEventArgs over = DropEvent(row, data, DragDrop.DragOverEvent, y);
        row.RaiseEvent(over);
        Check(over.Handled && over.Effects == DragDropEffects.Move, "Real routed drag-over accepts internal move and displays an insertion marker");
        DragEventArgs drop = DropEvent(row, data, DragDrop.DropEvent, y);
        row.RaiseEvent(drop);
        Check(drop.Handled && drop.Effects == DragDropEffects.Move, "Real routed drop performs internal reordering");
    }

    private static async Task TestReorderingAndEditingUiAsync()
    {
        string folder = Path.Combine(root, "editing UI media");
        Directory.CreateDirectory(folder);
        string song = Path.Combine(folder, "original.mp3");
        File.Copy(mp3, song);
        string wave = Path.Combine(folder, "wave.wav");
        File.Copy(stereo, wave);
        string windowsMedia = Path.Combine(folder, "windows.wma");
        File.Copy(wma, windowsMedia);
        var store = new LibraryStore(Path.Combine(root, "editing UI library"));
        var first = new Playlist { Name = "A", Tracks = [
            new Track { FilePath = song }, new Track { FilePath = wave }, new Track { FilePath = raw },
            new Track { FilePath = windowsMedia }
        ] };
        var second = new Playlist { Name = "B", Tracks = [new Track { FilePath = song }] };
        var third = new Playlist { Name = "WMA", Tracks = [new Track { FilePath = windowsMedia }] };
        foreach (Playlist playlist in new[] { first, second, third }) { playlist.Renumber(); store.Save(playlist); }
        var window = new MainWindow(store);
        window.Show();
        await Task.Delay(100);
        Playlist a = window.Playlists.Single(p => p.Id == first.Id);
        Playlist b = window.Playlists.Single(p => p.Id == second.Id);
        Playlist c = window.Playlists.Single(p => p.Id == third.Id);
        window.SelectedPlaylist = a;
        window.UpdateLayout();
        var firstRow = (ListBoxItem)window.PlaylistList.ItemContainerGenerator.ContainerFromItem(a);
        DropInternal(window, firstRow, null, c);
        Check(window.Playlists.SequenceEqual([c, a, b]) && window.SelectedPlaylist == a,
            "Dragging WMA to the top preserves the selected playlist");
        Check(store.LoadPlaylists(store.LoadSettings().PlaylistOrder).Select(p => p.Id).SequenceEqual([c.Id, a.Id, b.Id]),
            "Playlist drag order is immediately persistent");
        window.UpdateLayout();
        var lastPlaylistRow = (ListBoxItem)window.PlaylistList.ItemContainerGenerator.ContainerFromItem(b);
        DropInternal(window, lastPlaylistRow, null, c, lastPlaylistRow.ActualHeight - 1);
        Check(window.Playlists.SequenceEqual([a, b, c]), "Dropping on a playlist's lower half inserts after it");
        window.ReorderPlaylists(c, 0);
        string settingsPath = Path.Combine(store.Root, "settings.json");
        File.Move(settingsPath, settingsPath + ".saved");
        Directory.CreateDirectory(settingsPath);
        try {
            await ExpectEditFailureAsync(() => {
                window.ReorderPlaylists(b, 0);
                return Task.CompletedTask;
            }, "Playlist-order save errors are surfaced");
            Check(window.Playlists.SequenceEqual([c, a, b]) && window.Settings.PlaylistOrder.SequenceEqual([c.Id, a.Id, b.Id]),
                "Failed playlist-order persistence preserves both displayed order and settings");
        }
        finally {
            Directory.Delete(settingsPath);
            File.Move(settingsPath + ".saved", settingsPath);
        }
        Track[] tracks = a.Tracks.ToArray();
        window.FileGrid.SelectedItem = tracks[1];
        window.FileGrid.SelectedItems.Add(tracks[3]);
        window.UpdateLayout();
        var targetRow = (DataGridRow)window.FileGrid.ItemContainerGenerator.ContainerFromItem(tracks[0]);
        DropInternal(window, targetRow, a, new[] { tracks[1], tracks[3] });
        Check(a.Tracks.SequenceEqual([tracks[1], tracks[3], tracks[0], tracks[2]]),
            "Dragging multiple tracks moves them as a stable contiguous block");
        Check(window.FileGrid.SelectedItems.Count == 2 && window.FileGrid.SelectedItems.Contains(tracks[1]) &&
            window.FileGrid.SelectedItems.Contains(tracks[3]), "Reordering preserves multi-selection");
        Check(a.Tracks.Select(t => t.Sequence).SequenceEqual([1, 2, 3, 4]), "Reordering renumbers files");
        DropInternal(window, window.FileGrid, a, new[] { tracks[1], tracks[3] });
        Check(a.Tracks.SequenceEqual([tracks[0], tracks[2], tracks[1], tracks[3]]), "Dropping into empty file-panel space appends the block");
        var view = CollectionViewSource.GetDefaultView(window.FileGrid.ItemsSource);
        view.SortDescriptions.Add(new SortDescription(nameof(Track.FileName), ListSortDirection.Descending));
        window.FileGrid.Columns[1].SortDirection = ListSortDirection.Descending;
        window.ReorderTracks([tracks[3]], 0);
        Check(view.SortDescriptions.Count == 0 && window.FileGrid.Columns.All(column => column.SortDirection is null),
            "Changing playback sequence clears display-only column sorting");
        Check(store.LoadPlaylists().Single(p => p.Id == a.Id).Tracks.Select(t => t.Id).SequenceEqual(a.Tracks.Select(t => t.Id)),
            "File drag order persists by stable track identity");
        Track[] beforeNoOp = a.Tracks.ToArray();
        window.ReorderTracks([a.Tracks[0]], 1);
        Check(a.Tracks.SequenceEqual(beforeNoOp), "Dropping a file immediately after itself is a no-op");
        var rejectedData = new DataObject(MainWindow.ReorderFormat, new MainWindow.ReorderDrag(window, b, b.Tracks.ToArray()));
        DragEventArgs rejected = DropEvent(window.FileGrid, rejectedData, DragDrop.DropEvent, 1);
        window.FileGrid.RaiseEvent(rejected);
        Check(rejected.Handled && rejected.Effects == DragDropEffects.None && a.Tracks.SequenceEqual(beforeNoOp),
            "Cross-playlist internal drops are explicitly rejected rather than importing or corrupting order");

        window.FileGrid.SelectedItems.Clear();
        Check(!window.CanEditFiles, "Edit button is disabled without selected files");
        window.FileGrid.SelectedItem = tracks[0];
        Check(window.CanEditFiles, "Selecting a file enables the edit action");
        window.Width = window.MinWidth;
        window.UpdateLayout();
        Button addButton = Descendants<Button>(window).Single(button => AutomationProperties.GetName(button) == "Add files");
        Button editButton = Descendants<Button>(window).Single(button => AutomationProperties.GetName(button) == "Edit selected files");
        Check(editButton.TranslatePoint(new Point(editButton.ActualWidth, 0), window.MainPanels).X <= window.MainPanels.ActualWidth &&
            editButton.TranslatePoint(new Point(), window.MainPanels).X > addButton.TranslatePoint(new Point(), window.MainPanels).X,
            "Edit icon is to the right of Add and neither is clipped at minimum window width");
        Task singleDialog = DriveEditDialogAsync(window, dialog => {
            Check(dialog.FileNameCheck.IsEnabled && dialog.TitleCheck.IsEnabled &&
                dialog.ArtistCheck.IsEnabled && dialog.AlbumCheck.IsEnabled, "Single selection enables all four fields");
            Check(!dialog.SaveButton.IsEnabled, "No field changes are implicitly selected");
            dialog.FileNameCheck.IsChecked = true;
            dialog.FileNameBox.Text = "New song name";
            dialog.TitleCheck.IsChecked = true;
            dialog.TitleBox.Text = "New title";
        });
        await singleDialog;
        string renamed = Path.Combine(folder, "New song name.mp3");
        Check(tracks[0].FilePath == renamed && b.Tracks[0].FilePath == renamed &&
            tracks[0].Title == "New title" && b.Tracks[0].Title == "New title",
            "Rename and title edits update every playlist reference to the same physical file");
        Check(store.LoadPlaylists().Where(p => p.Id == a.Id || p.Id == b.Id).SelectMany(p => p.Tracks)
            .Where(t => t.FilePath == renamed).Count() == 2, "Updated cross-playlist references survive restart");
        Check(window.InfoTitle == "New title" && tracks[0].FileName == "New song name.mp3",
            "File grid and selected-file information immediately reflect the new name and title");
        window.FileGrid.SelectedItems.Add(tracks[3]);
        await DriveEditDialogAsync(window, dialog => {
            Check(!dialog.FileNameCheck.IsEnabled && !dialog.TitleCheck.IsEnabled &&
                !dialog.FileNameBox.IsEnabled && !dialog.TitleBox.IsEnabled, "Batch File name and Title controls are disabled");
            Check(dialog.ArtistCheck.IsEnabled && dialog.AlbumCheck.IsEnabled, "Batch Artist and Album remain available");
            dialog.ArtistCheck.IsChecked = true;
            dialog.ArtistBox.Text = "Batch artist";
            dialog.AlbumCheck.IsChecked = true;
            dialog.AlbumBox.Text = "Batch album";
        });
        Check(tracks[0].Artist == "Batch artist" && tracks[3].Artist == "Batch artist" &&
            b.Tracks[0].Album == "Batch album" && c.Tracks[0].Album == "Batch album",
            "Batch Artist/Album edits update selected files and all shared references");
        Check(tracks[0].Title == "New title" && tracks[3].Title == "", "Batch editing leaves each file's own title untouched");

        byte[] originalSong = File.ReadAllBytes(renamed);
        string blockedPath = Path.Combine(store.Root, $"{b.Id:N}.playlist.json");
        File.Move(blockedPath, blockedPath + ".saved");
        Directory.CreateDirectory(blockedPath);
        try {
            await ExpectEditFailureAsync(() => window.EditFilesAsync([tracks[0]], new(Album: "Must not stick")),
                "Playlist persistence failure reaches the editor as a visible error");
            Check(tracks[0].Album == "Batch album" && b.Tracks[0].Album == "Batch album" &&
                File.ReadAllBytes(renamed).SequenceEqual(originalSong), "Persistence failure restores in-memory metadata and original audio tags");
        }
        finally {
            Directory.Delete(blockedPath);
            File.Move(blockedPath + ".saved", blockedPath);
        }
        Check(store.LoadPlaylists().Single(p => p.Id == a.Id).Tracks.Single(t => t.Id == tracks[0].Id).Album == "Batch album",
            "Previously saved playlist is rolled back when a later playlist save fails");
        window.FileGrid.SelectedItems.Clear();
        window.FileGrid.SelectedItem = tracks[2];
        var rawDialog = new FilePropertiesDialog([tracks[2]], false, _ => Task.CompletedTask);
        Check(rawDialog.FileNameCheck.IsEnabled && !rawDialog.TitleCheck.IsEnabled &&
            !rawDialog.ArtistCheck.IsEnabled && !rawDialog.AlbumCheck.IsEnabled, "RAW editor explicitly enables renaming only");
        rawDialog.Close();
        window.FileGrid.SelectedItem = tracks[0];
        string added = Path.Combine(folder, "external drop.wav");
        File.Copy(stereo, added);
        int count = a.Tracks.Count;
        var external = new DataObject(DataFormats.FileDrop, new[] { added });
        DragEventArgs over = DropEvent(window.FileGrid, external, DragDrop.DragOverEvent, 1);
        window.FileGrid.RaiseEvent(over);
        Check(over.Effects == DragDropEffects.Copy, "External audio-file dragging retains Copy semantics");
        DragEventArgs drop = DropEvent(window.FileGrid, external, DragDrop.DropEvent, 1);
        window.FileGrid.RaiseEvent(drop);
        await WaitAsync(() => a.Tracks.Count == count + 1, 10000);
        Check(a.Tracks.Last().FilePath == added, "External file drop still imports audio rather than reordering");
        Check(window.NowPlaying == "No track playing", "Reordering and editing unrelated files never start playback");
        window.Close();
        var reopened = new MainWindow(store);
        reopened.Show();
        Check(reopened.Playlists.Select(p => p.Id).SequenceEqual([c.Id, a.Id, b.Id]), "Custom playlist order restores on the next launch");
        reopened.Close();
        Console.WriteLine("Routed drag/drop, multi-selection, persisted ordering, editor UI and shared-reference rollback passed.");
    }

    private static async Task DriveEditDialogAsync(MainWindow window, Action<FilePropertiesDialog> configure)
    {
        var completion = new TaskCompletionSource();
        _ = window.Dispatcher.BeginInvoke(async () => {
            try {
                var dialog = Application.Current.Windows.OfType<FilePropertiesDialog>().Single();
                configure(dialog);
                Click(dialog.SaveButton);
                await dialog.Saving;
                await WaitAsync(() => !dialog.IsVisible, 10000);
                completion.SetResult();
            }
            catch (Exception ex) {
                completion.SetException(ex);
                Application.Current.Windows.OfType<FilePropertiesDialog>().FirstOrDefault()?.Close();
            }
        });
        Click(Descendants<Button>(window).Single(button => AutomationProperties.GetName(button) == "Edit selected files"));
        await completion.Task;
    }

    private static async Task TestEditingOpenTrackAsync()
    {
        string path = Path.Combine(root, "playing editable.wav");
        File.Copy(stereo, path);
        var store = new LibraryStore(Path.Combine(root, "playing edit library"));
        var list = new Playlist { Name = "Playing edits", Tracks = [new Track { FilePath = path }] };
        store.Save(list);
        var window = new MainWindow(store);
        window.Show();
        window.VolumeSlider.Value = 0;
        await Task.Delay(100);
        Click(window.PlayButton);
        await WaitAsync(() => window.PlaybackState == "Playing", 10000);
        Click(window.PlayButton);
        string nowPlaying = window.NowPlaying;
        window.ReorderTracks([window.SelectedTrack!], 1);
        Check(window.NowPlaying == nowPlaying && window.PlaybackState is "Paused" or "Stopped",
            "Reordering does not close or restart the open track");
        await window.EditFilesAsync([window.SelectedTrack!], new(FileName: "Edited open file", Title: "Edited while open"));
        Check(window.NowPlaying == "No track playing" && window.PlaybackState == "Stopped" &&
            File.Exists(Path.Combine(root, "Edited open file.wav")), "Editing waits for native file release, saves and leaves playback stopped");
        window.Close();
    }
}
