using System.IO;
using System.Net;
using System.Net.Http;
using System.Reflection;
using System.Text;
using System.Text.Json;
using System.Windows;
using System.Windows.Automation;
using System.Windows.Controls;
using System.Windows.Media;
using System.Windows.Media.Imaging;
using WPlayer;
using Track = WPlayer.Track;

internal static partial class Program
{
    private static byte[] OnlinePicture()
    {
        var image = BitmapSource.Create(2, 2, 96, 96, PixelFormats.Bgra32, null,
            new byte[] { 255, 0, 0, 255, 0, 255, 0, 255, 0, 0, 255, 255, 255, 255, 0, 255 }, 8);
        var encoder = new PngBitmapEncoder();
        encoder.Frames.Add(BitmapFrame.Create(image));
        using var stream = new MemoryStream();
        encoder.Save(stream);
        return stream.ToArray();
    }

    private static string SearchJson(params SongCandidate[] songs) => JsonSerializer.Serialize(songs.Select(song => new {
        id = song.Id, trackName = song.Title, artistName = song.Artist, albumName = song.Album,
        duration = song.Duration, syncedLyrics = song.SyncedLyrics, plainLyrics = song.PlainLyrics,
        instrumental = song.Instrumental
    }));

    private sealed class LookupHandler(Func<HttpRequestMessage, HttpResponseMessage> response) : HttpMessageHandler
    {
        internal List<Uri> Requests { get; } = [];
        protected override Task<HttpResponseMessage> SendAsync(HttpRequestMessage request, CancellationToken token)
        {
            token.ThrowIfCancellationRequested();
            Requests.Add(request.RequestUri!);
            Check(request.Headers.UserAgent.ToString().Contains("WPlayer/"), "Every online request identifies WPlayer");
            return Task.FromResult(response(request));
        }
    }

    private sealed class NonSeekableStream(byte[] bytes) : MemoryStream(bytes)
    {
        public override bool CanSeek => false;
    }

    private sealed class WaitingStream : MemoryStream
    {
        public override bool CanSeek => false;
        public override async ValueTask<int> ReadAsync(Memory<byte> buffer, CancellationToken token = default)
        {
            await Task.Delay(Timeout.Infinite, token);
            return 0;
        }
    }

    private sealed class FixtureLookup : ISongLookup
    {
        internal List<SongQuery> Queries { get; } = [];
        internal IReadOnlyList<SongMatch> Matches { get; set; } = [];
        internal Func<SongQuery, IReadOnlyList<SongMatch>>? Search { get; set; }
        internal bool Block { get; set; }
        internal int Covers { get; private set; }
        public async Task<IReadOnlyList<SongMatch>> SearchAsync(SongQuery query, CancellationToken token)
        {
            Queries.Add(query);
            if (Block) await Task.Delay(Timeout.Infinite, token);
            token.ThrowIfCancellationRequested();
            return Search?.Invoke(query) ?? Matches;
        }
        public Task<byte[]?> GetCoverAsync(SongCandidate song, CancellationToken token)
        {
            token.ThrowIfCancellationRequested();
            Covers++;
            return Task.FromResult<byte[]?>(OnlinePicture());
        }
    }

    private static async Task ExpectLookupFailureAsync(Func<Task> action, string message)
    {
        bool failed = false;
        try { await action(); }
        catch (Exception ex) when (FetchPropertiesDialog.IsExpectedError(ex) || ex is OperationCanceledException) { failed = true; }
        Check(failed, message);
    }

    private static async Task TestOnlineSongsAsync()
    {
        var query = new SongQuery("Studio Song", "Example Artist", "", 120);
        var exact = new SongCandidate(1, "Studio Song", "Example Artist", "Example Album", 121, "[00:01]Synthetic words");
        var live = exact with { Id = 2, Title = "Studio Song (Live)" };
        var cover = exact with { Id = 3, Artist = "Other Artist" };
        var longSong = exact with { Id = 4, Duration = 130 };
        var ranked = SongMatching.Rank(query, [live, cover, longSong, exact]);
        Check(ranked[0].Song == exact && SongMatching.Automatic(query, ranked) == exact,
            "An exact title/artist/duration match outranks a live version, cover and wrong length");
        Check(SongMatching.Automatic(query, SongMatching.Rank(query, [live, cover, longSong])) is null,
            "Near title/artist matches and duration mismatches cannot trigger automatic writes");
        Check(SongMatching.Automatic(query with { Artist = "" }, ranked) is null &&
            SongMatching.Automatic(query with { Duration = 0 }, ranked) is null, "Unknown artist or duration requires review");
        Check(SongMatching.Automatic(query, SongMatching.Rank(query, [exact, exact with { Id = 9, Album = "Another Album" }])) is null,
            "Ambiguous album alternatives are not auto-applied");
        Check(SongMatching.Automatic(query with { Album = "Known album" }, ranked) is null, "A conflicting known album blocks automatic replacement");
        Check(SongMatching.Automatic(query, SongMatching.Rank(query, [exact, exact with { Id = 10 }])) is not null,
            "Duplicate lyric records with the same identity do not create false metadata ambiguity");
        Check(SongMatching.Normalize("\uff21\uff22\uff23 - \u6674\u5929") == "abc\u6674\u5929",
            "Matching normalizes full-width Latin letters, punctuation and Chinese text");
        var chinese = new SongCandidate(11, "\u6674\u5929", "\u5468\u6770\u4f26", "\u53f6\u60e0\u7f8e", 269);
        var chineseQuery = new SongQuery(chinese.Title, chinese.Artist, "", 269.5);
        Check(SongMatching.Automatic(chineseQuery, SongMatching.Rank(chineseQuery, [chinese])) == chinese,
            "Chinese exact names and duration can qualify without transliteration");
        SongQuery inferred = SongQuery.FromTrack(new Track { FilePath = @"C:\private\01. Example Artist - Studio Song.mp3" });
        Check(inferred.Title == "Studio Song" && inferred.Artist == "Example Artist", "A clear track number and Artist - Title filename provide search hints");
        Check(SongQuery.FromTrack(new Track { FilePath = @"C:\private\99 Luftballons.mp3" }).Title == "99 Luftballons",
            "A numeric song title is not mistaken for a track-number prefix");

        if (Environment.GetEnvironmentVariable("WPLAYER_TEST_LIVE_LOOKUP") == "1") {
            var liveLookup = new OnlineSongLookup();
            foreach (SongQuery publicQuery in new[] { new SongQuery("Hello", "Adele", "", 295), chineseQuery }) {
                IReadOnlyList<SongMatch> found = await liveLookup.SearchAsync(publicQuery, default);
                Check(found.Count > 0 && found.Any(m => m.Song.LyricsText.Length > 0), "Live public example returns metadata and lyrics");
                Console.WriteLine($"Live public catalog: {found.Count} candidates, {found.Count(m => m.Song.SyncedLyrics.Length > 0)} timed-lyrics options.");
            }
            Check(await liveLookup.GetCoverAsync(new(0, "Hello", "Adele", "25", 295), default) is { Length: > 0 },
                "Live MusicBrainz / Cover Art Archive lookup returns validated artwork");
            Console.WriteLine("Live public album-art lookup succeeded.");
        }

        using (var handler = new LookupHandler(_ => new(HttpStatusCode.OK) { Content = new StringContent(SearchJson(exact, live, cover), Encoding.UTF8, "application/json") }))
        using (var client = new HttpClient(handler)) {
            var service = new OnlineSongLookup(client);
            IReadOnlyList<SongMatch> found = await service.SearchAsync(query, default);
            Check(found.Count == 3 && found[0].Song.Id == exact.Id, "The public search response is parsed, bounded and ranked");
            Check(handler.Requests.Count == 1 && handler.Requests[0].Query.Contains("Studio%20Song") &&
                !handler.Requests[0].ToString().Contains("private"), "Lookup transmits only search names, not audio paths");
            await ExpectLookupFailureAsync(() => service.SearchAsync(query with { Title = new string('x', 257) }, default),
                "Unbounded search fields are rejected before networking");
        }
        foreach (HttpStatusCode code in new[] { HttpStatusCode.TooManyRequests, HttpStatusCode.ServiceUnavailable, HttpStatusCode.NotFound }) {
            using var handler = new LookupHandler(_ => new(code) { Content = new StringContent("Service unavailable") });
            using var client = new HttpClient(handler);
            await ExpectLookupFailureAsync(() => new OnlineSongLookup(client).SearchAsync(query, default),
                $"HTTP {(int)code} is an error, not a successful empty search");
        }
        foreach (string body in new[] { "invalid JSON", "{}", "[null]", "[{}]" }) {
            using var handler = new LookupHandler(_ => new(HttpStatusCode.OK) { Content = new StringContent(body) });
            using var client = new HttpClient(handler);
            await ExpectLookupFailureAsync(() => new OnlineSongLookup(client).SearchAsync(query, default), "Malformed provider data is reported explicitly");
        }
        using (var handler = new LookupHandler(_ => {
            var response = new HttpResponseMessage(HttpStatusCode.OK) { Content = new ByteArrayContent([]) };
            response.Content.Headers.ContentLength = 7 * 1024 * 1024;
            return response;
        }))
        using (var client = new HttpClient(handler)) {
            await ExpectLookupFailureAsync(() => new OnlineSongLookup(client).SearchAsync(query, default), "Oversized declared responses are rejected");
        }
        using (var handler = new LookupHandler(_ => new(HttpStatusCode.OK) {
            Content = new StreamContent(new NonSeekableStream(new byte[6 * 1024 * 1024 + 1]))
        }))
        using (var client = new HttpClient(handler)) {
            await ExpectLookupFailureAsync(() => new OnlineSongLookup(client).SearchAsync(query, default), "Oversized response bodies are bounded");
        }
        using (var handler = new LookupHandler(_ => new(HttpStatusCode.OK) { Content = new StreamContent(new WaitingStream()) }))
        using (var client = new HttpClient(handler))
        using (var cancellation = new CancellationTokenSource(50)) {
            await ExpectLookupFailureAsync(() => new OnlineSongLookup(client).SearchAsync(query, cancellation.Token),
                "Cancellation also interrupts a response body that stalls after its headers arrive");
        }
        using (var handler = new LookupHandler(_ => {
            var response = new HttpResponseMessage(HttpStatusCode.Redirect);
            response.Headers.Location = new Uri("http://127.0.0.1/private");
            return response;
        }))
        using (var client = new HttpClient(handler)) {
            await ExpectLookupFailureAsync(() => new OnlineSongLookup(client).SearchAsync(query, default), "Untrusted or non-HTTPS redirects are rejected before following them");
            Check(handler.Requests.Count == 1, "No request is made to the rejected redirect");
        }
        byte[] picture = OnlinePicture();
        Guid release = Guid.NewGuid();
        using (var handler = new LookupHandler(request => request.RequestUri!.Host switch {
            "musicbrainz.org" => new(HttpStatusCode.OK) { Content = new StringContent(JsonSerializer.Serialize(new {
                releases = new[] { new Dictionary<string, object> { ["id"] = release, ["title"] = exact.Album,
                    ["artist-credit"] = new[] { new { name = exact.Artist } } } }
            })) },
            "coverartarchive.org" => RedirectImage(),
            "archive.org" => new(HttpStatusCode.OK) { Content = new ByteArrayContent(picture) },
            _ => throw new InvalidOperationException("Unexpected host")
        }))
        using (var client = new HttpClient(handler)) {
            Check((await new OnlineSongLookup(client).GetCoverAsync(exact, default))!.SequenceEqual(picture),
                "An exact album/artist release resolves through Cover Art Archive to validated artwork");
            Check(handler.Requests.Count == 3 && handler.Requests[1].AbsolutePath.EndsWith("/front-250"),
                "Cover requests use the bounded-size front-cover endpoint");
        }
        await TestOnlineAssetTransactionsAsync(picture);
        await TestOnlineDialogsAsync(exact, picture);
        Console.WriteLine("Opt-in song lookup, conservative matching, online dialogs and transactional lyrics/artwork passed.");

        static HttpResponseMessage RedirectImage()
        {
            var response = new HttpResponseMessage(HttpStatusCode.TemporaryRedirect);
            response.Headers.Location = new Uri("https://archive.org/download/test/front.png");
            return response;
        }
    }

    private static async Task TestOnlineAssetTransactionsAsync(byte[] picture)
    {
        string folder = Path.Combine(root, "online assets");
        Directory.CreateDirectory(folder);
        const string lyrics = "[00:00.00]Synthetic first line\n[00:01.00]Synthetic next line";
        foreach (string original in new[] { stereo, mp3, wma, raw }) {
            string path = Path.Combine(folder, "fetched " + Path.GetExtension(original).TrimStart('.') + Path.GetExtension(original));
            File.Copy(original, path);
            byte[] audio = AudioPayload(path);
            bool isRaw = AudioFiles.IsRaw(path);
            await AudioFileEditor.ApplyAsync([path], new(Lyrics: lyrics, Artwork: isRaw ? null : picture), _ => Task.CompletedTask);
            Check(File.ReadAllText(Path.ChangeExtension(path, ".lrc")) == lyrics, "Downloaded synthetic lyrics are saved as a sidecar: " + Path.GetExtension(path));
            LyricsDocument loaded = await Lyrics.LoadAsync(path);
            Check(loaded.Warning is null && loaded.IsTimed && loaded.Lines.Count == 2, "Fetched sidecars are displayed for every supported format: " + Path.GetExtension(path));
            if (!isRaw) {
                using TagLib.File file = TagLib.File.Create(path);
                Check(file.Tag.Pictures.Any(p => p.Data.Data.SequenceEqual(picture)), "Downloaded artwork is embedded and verified: " + Path.GetExtension(path));
            }
            if (!isRaw) {
                ArtworkResult loadedPicture = await Artwork.LoadAsync(path);
                Check(loadedPicture.Image is not null && loadedPicture.Warning is null,
                    "The information panel can load newly embedded artwork without stale Shell thumbnails: " + Path.GetExtension(path));
            }
            Check(AudioPayload(path).SequenceEqual(audio), "Online assets preserve the encoded audio payload: " + Path.GetExtension(path));
            byte[] before = File.ReadAllBytes(path);
            await ExpectEditFailureAsync(() => AudioFileEditor.ApplyAsync([path], new(Lyrics: "Replacement"), _ => Task.CompletedTask),
                "Existing sidecars cannot be replaced implicitly");
            if (!isRaw) {
                await ExpectEditFailureAsync(() => AudioFileEditor.ApplyAsync([path], new(Artwork: picture), _ => Task.CompletedTask),
                    "Existing artwork cannot be replaced implicitly");
            }
            await ExpectEditFailureAsync(() => AudioFileEditor.ApplyAsync([path],
                new(Title: isRaw ? null : "Rolled back", Lyrics: "[00:00]Replacement", ReplaceLyrics: true),
                _ => throw new IOException("Injected playlist persistence failure")), "A failed playlist save rolls back downloaded sidecars and tags");
            Check(File.ReadAllBytes(path).SequenceEqual(before) && File.ReadAllText(Path.ChangeExtension(path, ".lrc")) == lyrics,
                "Rollback restores old sidecar content and the entire audio file");
            await AudioFileEditor.ApplyAsync([path], new(Lyrics: "[00:00]Explicit replacement", ReplaceLyrics: true), _ => Task.CompletedTask);
            Check(File.ReadAllText(Path.ChangeExtension(path, ".lrc")) == "[00:00]Explicit replacement",
                "Explicit sidecar replacement succeeds");
        }
        string rollback = Path.Combine(folder, "new sidecar rollback.mp3");
        File.Copy(mp3, rollback);
        await ExpectEditFailureAsync(() => AudioFileEditor.ApplyAsync([rollback], new(Artwork: picture, Lyrics: lyrics),
            _ => throw new IOException("Injected persistence failure")), "New artwork and a new sidecar roll back together");
        Check(File.ReadAllBytes(rollback).SequenceEqual(File.ReadAllBytes(mp3)) && !File.Exists(Path.ChangeExtension(rollback, ".lrc")),
            "Rollback removes a newly created sidecar and restores original picture-free audio");
        string existingSidecar = Path.ChangeExtension(rollback, ".lrc");
        File.WriteAllText(existingSidecar, lyrics);
        byte[] originalAudio = File.ReadAllBytes(rollback);
        using (var locked = new FileStream(existingSidecar, FileMode.Open, FileAccess.Read, FileShare.Read)) {
            await ExpectEditFailureAsync(() => AudioFileEditor.ApplyAsync([rollback],
                new(Title: "Must roll back", Lyrics: "[00:00]Replacement", ReplaceLyrics: true), _ => Task.CompletedTask),
                "A locked sidecar can fail after audio replacement without leaving modified audio");
        }
        Check(File.ReadAllBytes(rollback).SequenceEqual(originalAudio) && File.ReadAllText(existingSidecar) == lyrics,
            "Late sidecar-commit failure restores tags and preserves existing lyrics");
        FileStream? recoveryLock = null;
        string recoveryMessage = "";
        try {
            await AudioFileEditor.ApplyAsync([rollback], new(Title: "Must restore", Lyrics: "[00:00]Failed replacement", ReplaceLyrics: true),
                _ => {
                    recoveryLock = new FileStream(existingSidecar, FileMode.Open, FileAccess.Read, FileShare.Read);
                    throw new IOException("Injected failure with a locked sidecar rollback");
                });
        }
        catch (IOException ex) { recoveryMessage = ex.Message; }
        finally { recoveryLock?.Dispose(); }
        string recovery = Directory.GetFiles(folder, "new sidecar rollback.lrc.wplayer-*.bak").Single();
        Check(recoveryMessage.Contains(recovery) && File.ReadAllBytes(rollback).SequenceEqual(originalAudio),
            "Failed lyric rollback retains and identifies its recovery backup while still restoring the audio");
        File.Replace(recovery, existingSidecar, null);
        Check(File.ReadAllText(existingSidecar) == lyrics, "Retained sidecar backup contains the original recoverable lyrics");
        await ExpectEditFailureAsync(() => AudioFileEditor.ApplyAsync([rollback], new(Lyrics: new string('a', 2 * 1024 * 1024 + 1)), _ => Task.CompletedTask),
            "Oversized lyrics fail before writes");
        await ExpectEditFailureAsync(() => AudioFileEditor.ApplyAsync([rollback], new(Artwork: [1, 2, 3]), _ => Task.CompletedTask),
            "Non-image artwork is rejected before writes");
        string cancelledPath = Path.Combine(folder, "cancelled download.mp3");
        File.Copy(mp3, cancelledPath);
        bool cancelled = false;
        try { await AudioFileEditor.ApplyAsync([cancelledPath], new(Lyrics: lyrics), _ => Task.CompletedTask, new(true)); }
        catch (OperationCanceledException) { cancelled = true; }
        Check(cancelled && !File.Exists(Path.ChangeExtension(cancelledPath, ".lrc")) &&
            File.ReadAllBytes(cancelledPath).SequenceEqual(File.ReadAllBytes(mp3)), "Cancellation before staging creates no fetched sidecar or audio changes");
        Check(!Directory.EnumerateFiles(folder).Any(p => Path.GetFileName(p).Contains(".wplayer-")),
            "Asset successes, failures and cancellation clean all staging files and backups");
    }

    private static async Task TestOnlineDialogsAsync(SongCandidate example, byte[] picture)
    {
        string folder = Path.Combine(root, "online UI");
        Directory.CreateDirectory(folder);
        string path = Path.Combine(folder, "local name.mp3");
        File.Copy(mp3, path);
        string otherPath = Path.Combine(folder, "other selection.mp3");
        File.Copy(mp3, otherPath);
        var track = new Track { FilePath = path, Title = example.Title, Artist = example.Artist, DurationSeconds = example.Duration };
        var store = new LibraryStore(Path.Combine(root, "online UI library"));
        var playlist = new Playlist { Name = "Online test", Tracks = [track, new Track { FilePath = otherPath }] };
        var shared = new Playlist { Name = "Shared", Tracks = [new Track { FilePath = path }] };
        store.Save(playlist); store.Save(shared);
        var lookup = new FixtureLookup { Matches = SongMatching.Rank(SongQuery.FromTrack(track), [example]) };
        var window = new MainWindow(store) { SongLookupFactory = () => lookup };
        window.Show();
        await Task.Delay(50);
        try {
            window.SelectedPlaylist = window.Playlists.Single(p => p.Id == playlist.Id);
            track = window.SelectedPlaylist.Tracks[0];
            window.FileGrid.SelectedItem = track;
            Check(lookup.Queries.Count == 0, "Startup, selection and local artwork/lyrics loads perform no online requests");
            window.Width = window.MinWidth;
            window.UpdateLayout();
            Button refresh = Descendants<Button>(window).Single(b => AutomationProperties.GetName(b) == "Fetch playlist properties");
            Button edit = Descendants<Button>(window).Single(b => AutomationProperties.GetName(b) == "Edit selected files");
            Check(refresh.TranslatePoint(new(refresh.ActualWidth, 0), window.MainPanels).X <= window.MainPanels.ActualWidth &&
                refresh.TranslatePoint(new(), window.MainPanels).X > edit.TranslatePoint(new(), window.MainPanels).X,
                "Refresh is after the pencil and remains visible at minimum width");
            var driven = new TaskCompletionSource();
            _ = window.Dispatcher.BeginInvoke(async () => {
                FetchPropertiesDialog? dialog = null;
                try {
                    await WaitAsync(() => Application.Current.Windows.OfType<FetchPropertiesDialog>().Any(d => d.IsLoaded), 5000);
                    dialog = Application.Current.Windows.OfType<FetchPropertiesDialog>().Single();
                    await dialog.Searching;
                    Check(dialog.FileNameBox.Text == "local name", "Fetch property targets the context row, not another primary multi-selection");
                    Check(dialog.Candidates.Items.Count == 1 && dialog.LyricsList.Items.Count == 1,
                        "The row context action displays candidate properties and possible lyrics");
                    dialog.Candidates.SelectedIndex = 0;
                    Check(dialog.TitleBox.Text == example.Title && dialog.AlbumBox.Text == example.Album && dialog.LyricsList.SelectedItem is SongMatch,
                        "Selecting a candidate fills editable fields and selects its matching lyrics");
                    dialog.TitleBox.Text = "Changed title";
                    Check(dialog.LyricsList.SelectedItem is null && dialog.LyricsList.Items.Count == 0,
                        "Editing search properties invalidates stale lyric selections");
                    SongCandidate changed = example with { Title = "Changed title" };
                    lookup.Matches = SongMatching.Rank(new(changed.Title, changed.Artist, changed.Album, changed.Duration), [changed]);
                    Click(dialog.SearchButton);
                    await dialog.Searching;
                    Check(lookup.Queries.Last().Title == changed.Title && lookup.Queries.Last().Album == changed.Album,
                        "Refresh lyrics searches using the edited properties");
                    dialog.Candidates.SelectedIndex = 0;
                    dialog.FileNameCheck.IsChecked = true;
                    dialog.FileNameBox.Text = "Reviewed song";
                    dialog.CoverCheck.IsChecked = true;
                    Click(dialog.SaveButton);
                    await dialog.Saving;
                    Check(!dialog.IsVisible, "Successful reviewed saving closes the modal window");
                    driven.TrySetResult();
                }
                catch (Exception ex) { driven.TrySetException(ex); }
                finally { if (dialog?.IsVisible == true) dialog.Close(); }
            });
            window.FileGrid.SelectedItem = window.SelectedPlaylist.Tracks[1];
            window.FileGrid.SelectedItems.Add(track);
            window.UpdateLayout();
            var contextRow = (DataGridRow)window.FileGrid.ItemContainerGenerator.ContainerFromItem(track);
            var opening = (ContextMenuEventArgs)Activator.CreateInstance(typeof(ContextMenuEventArgs),
                BindingFlags.NonPublic | BindingFlags.Instance, null, [contextRow, true], null)!;
            contextRow.RaiseEvent(opening);
            window.FileGrid.ContextMenu.Items.OfType<MenuItem>().Single(m => Equals(m.Header, "_Fetch property..."))
                .RaiseEvent(new RoutedEventArgs(MenuItem.ClickEvent));
            await driven.Task;
            string renamed = Path.Combine(folder, "Reviewed song.mp3");
            Check(track.FilePath == renamed && track.Title == "Changed title" &&
                window.Playlists.Single(p => p.Id == shared.Id).Tracks[0].FilePath == renamed,
                "Reviewed metadata and filename changes update all shared playlist references");
            using (TagLib.File file = TagLib.File.Create(renamed)) {
                Check(file.Tag.Title == "Changed title" && file.Tag.Pictures.Any(p => p.Data.Data.SequenceEqual(picture)),
                    "Reviewed metadata and downloaded picture reach the actual audio file");
            }
            Check(File.Exists(Path.ChangeExtension(renamed, ".lrc")) && window.NowPlaying == "No track playing",
                "Reviewed lyrics are saved without starting playback");
            byte[] original = File.ReadAllBytes(renamed);
            var cancelLookup = new FixtureLookup { Block = true };
            var cancelled = new FetchPropertiesDialog(track, cancelLookup, (_, _) => throw new InvalidOperationException("Cancel must not save"));
            cancelled.Show();
            await WaitAsync(() => cancelLookup.Queries.Count == 1, 5000);
            cancelled.Close();
            await cancelled.Searching;
            Check(!cancelled.IsVisible && File.ReadAllBytes(renamed).SequenceEqual(original), "Closing an in-flight lookup cancels the request and leaves audio unchanged");
            await TestPlaylistFetchAsync(folder, example);
        }
        finally { window.Close(); }
    }

    private static async Task TestPlaylistFetchAsync(string folder, SongCandidate example)
    {
        var tracks = new List<Track>();
        foreach (string title in new[] { example.Title, "Ambiguous", "Failure" }) {
            string path = Path.Combine(folder, title + ".mp3");
            File.Copy(mp3, path);
            tracks.Add(new() { FilePath = path, Title = title, Artist = example.Artist, DurationSeconds = example.Duration });
        }
        var lookup = new FixtureLookup { Search = query => query.Title switch {
            "Failure" => throw new HttpRequestException("Injected provider outage"),
            "Ambiguous" => SongMatching.Rank(query, [example with { Title = query.Title },
                example with { Id = 20, Title = query.Title, Album = "Other album" }]),
            _ => SongMatching.Rank(query, [example])
        }};
        int saves = 0;
        Task Apply(Track track, MetadataEdit edit, CancellationToken token)
        {
            saves++;
            return AudioFileEditor.ApplyAsync([track.FilePath], edit, _ => Task.CompletedTask, token);
        }
        var dialog = new PlaylistFetchDialog(tracks, lookup, Apply);
        dialog.Show();
        try {
            Check(lookup.Queries.Count == 0, "Opening playlist refresh asks before making online requests");
            Click(dialog.StartButton);
            await dialog.Fetching;
            Check(saves == 1 && dialog.StatusText.Text.Contains("1 updated, 1 skipped, 1 failed"),
                "Playlist lookup applies only confident matches and reports skipped/error files separately");
            Check(dialog.Results.Items.Cast<string>().Any(s => s.Contains("Injected provider outage")),
                "Per-file provider failures remain visible in batch results");
            Check(tracks.All(t => File.Exists(t.FilePath)) && tracks[0].FileName == example.Title + ".mp3",
                "Playlist fetching never renames files");
        }
        finally { dialog.Close(); }
        string sidecar = Path.ChangeExtension(tracks[0].FilePath, ".lrc");
        byte[] savedLyrics = File.ReadAllBytes(sidecar), savedAudio = File.ReadAllBytes(tracks[0].FilePath);
        var secondLookup = new FixtureLookup { Matches = SongMatching.Rank(SongQuery.FromTrack(tracks[0]), [example]) };
        var second = new PlaylistFetchDialog([tracks[0]], secondLookup, Apply);
        second.Show();
        try {
            Click(second.StartButton);
            await second.Fetching;
            Check(secondLookup.Covers == 0 && File.ReadAllBytes(sidecar).SequenceEqual(savedLyrics) &&
                AudioPayload(tracks[0].FilePath).SequenceEqual(AudioPayloadFromSaved(savedAudio)),
                "Repeated automatic fetching preserves existing lyrics, artwork and encoded audio");
        }
        finally { second.Close(); }
        var blocking = new FixtureLookup { Block = true };
        var cancelled = new PlaylistFetchDialog(tracks, blocking, (_, _, _) => throw new InvalidOperationException("Cancel must not write"));
        cancelled.Show();
        Click(cancelled.StartButton);
        await WaitAsync(() => blocking.Queries.Count == 1, 5000);
        cancelled.Close();
        await cancelled.Fetching;
        Check(!cancelled.IsVisible && cancelled.StatusText.Text.StartsWith("Cancelled:"), "Cancelling a playlist request closes cleanly without starting writes");

        byte[] AudioPayloadFromSaved(byte[] bytes)
        {
            string path = Path.Combine(folder, "saved payload comparison.mp3");
            File.WriteAllBytes(path, bytes);
            return AudioPayload(path);
        }
    }
}
