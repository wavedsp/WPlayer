using System.Diagnostics;
using System.IO;
using System.Text;
using System.Text.Json;
using System.Runtime.InteropServices;
using System.Windows;
using System.Windows.Automation;
using System.Windows.Controls;
using System.Windows.Controls.Primitives;
using System.Windows.Data;
using System.Windows.Input;
using System.Windows.Media;
using System.Windows.Media.Imaging;
using System.Windows.Threading;
using WPlayer;
using WPlayer.Tests;
using Track = WPlayer.Track;

internal static partial class Program
{
    private static int assertions;
    private static readonly List<string> bindingErrors = [];
    private static string root = "";
    private static string stereo = "";
    private static string raw = "";
    private static string mp3 = "";
    private static string wma = "";

    [STAThread]
    private static int Main(string[] args)
    {
        if (args is ["--instance-probe", var name, var result, var release])
            return InstanceProbe(name, result, release);
        if (args.Length == 1 && Environment.GetEnvironmentVariable("WPLAYER_TEST_HANDOFF_CAPTURE") is { } capturePath) {
            var capture = new HandoffCapture(args, Environment.CurrentDirectory);
            File.WriteAllText(capturePath + ".tmp", JsonSerializer.Serialize(capture));
            File.Move(capturePath + ".tmp", capturePath);
            return 0;
        }
        bool uiOnly = args is ["--ui-only"];
        bool infoOnly = args is ["--info-only"];
        bool noInput = args is ["--playback-only", "--no-input"];
        bool playbackOnly = args is ["--playback-only"] || noInput;
        if (args.Length != 0 && !uiOnly && !playbackOnly && !infoOnly) {
            Console.Error.WriteLine("Usage: WPlayer.Tests [--info-only|--ui-only|--playback-only [--no-input]]");
            return 2;
        }
        var app = new App { StartMainWindow = false };
        app.InitializeComponent();
        app.ShutdownMode = ShutdownMode.OnExplicitShutdown;
        SynchronizationContext.SetSynchronizationContext(new DispatcherSynchronizationContext());
        var trace = new BindingTrace();
        PresentationTraceSources.DataBindingSource.Listeners.Add(trace);
        root = Path.Combine(Path.GetTempPath(), "WPlayerTests", Guid.NewGuid().ToString("N") + " space \u97f3\u9891");
        Directory.CreateDirectory(root);
        Task task = RunAsync(uiOnly, playbackOnly, noInput, infoOnly);
        var dispatcher = Dispatcher.CurrentDispatcher;
        task.ContinueWith(_ => dispatcher.BeginInvokeShutdown(DispatcherPriority.Background), TaskScheduler.Default);
        Dispatcher.Run();
        try {
            task.GetAwaiter().GetResult();
            Console.WriteLine(infoOnly
                ? $"PASS: {assertions} information/lyrics visibility, layout and persistence assertions; live playback was NOT run."
                : playbackOnly
                ? noInput
                    ? $"PASS: {assertions} playback, UI seek and single-instance assertions; physical mouse gestures were NOT run."
                    : $"PASS: {assertions} playback, seek-gesture and single-instance assertions."
                : uiOnly
                ? $"PASS: {assertions} UI-only assertions; live playback and playback-navigation integration tests were NOT run."
                : $"PASS: {assertions} assertions (persistence, ordering, PCM, MP3/WMA, stereo playback, and UI).");
            return 0;
        }
        catch (Exception ex) {
            Console.Error.WriteLine(ex);
            Console.Error.WriteLine($"Test data retained at {root}");
            return 1;
        }
        finally {
            PresentationTraceSources.DataBindingSource.Listeners.Remove(trace);
        }
    }

    private static async Task RunAsync(bool uiOnly, bool playbackOnly, bool noInput, bool infoOnly)
    {
        await Task.Yield();
        stereo = Path.Combine(root, "left 440 right 660 stereo.wav");
        raw = Path.Combine(root, "stereo raw.pcm");
        mp3 = Path.Combine(root, "stereo encoded.mp3");
        wma = Path.Combine(root, "stereo encoded.wma");
        byte[] samples = Samples(44100, 2, 2);
        File.WriteAllBytes(raw, samples);
        using (var wave = File.Create(stereo)) {
            PcmWave.WriteHeader(wave, samples.Length, 44100, 2, 16);
            wave.Write(samples);
        }

        await Task.Run(() => {
            MediaFixtures.Encode(stereo, mp3, false);
            MediaFixtures.Encode(stereo, wma, true);
        });
        Console.WriteLine("Generated stereo WAV, raw PCM, MP3, and WMA fixtures using Windows codecs.");
        TestStorage();
        await TestSingleInstanceAsync();
        TestOrder();
        await TestPcmAsync();
        if (infoOnly) {
            await TestInfoVisibilityAsync();
            await TestWindowLayoutAsync();
            await TestNonPlaybackUiAsync();
        }
        else if (playbackOnly) {
            await TestPlaybackAsync();
            await TestSeekWindowAsync(noInput);
        }
        else {
            await TestImportAndHandoffAsync();
            await TestContextMenusAsync();
            await TestFileEditingAsync();
            await TestReorderingAndEditingUiAsync();
            await TestOnlineSongsAsync();
            await TestInfoVisibilityAsync();
            if (uiOnly) {
                await TestWindowLayoutAsync();
                await TestNonPlaybackUiAsync();
            }
            else {
                await TestStartupLatencyAsync();
                await TestPlaybackAsync();
                await TestEditingOpenTrackAsync();
                await TestAppearanceAndArtworkAsync();
                await TestWindowLayoutAsync();
                await TestLyricsAndRememberedTrackAsync();
                await TestPlaylistMemoryAsync();
                await TestUiAsync();
                await TestWinsapHandoffAsync();
            }
        }
        Check(bindingErrors.Count == 0, "No WPF binding errors: " + string.Join("\n", bindingErrors));
        foreach (string file in Directory.EnumerateFiles(root, "*", SearchOption.AllDirectories)) File.Delete(file);
        foreach (string directory in Directory.EnumerateDirectories(root, "*", SearchOption.AllDirectories).OrderByDescending(d => d.Length)) Directory.Delete(directory);
        Directory.Delete(root);
    }

    private static void Check(bool condition, string message)
    {
        assertions++;
        if (!condition) throw new InvalidOperationException("FAIL: " + message);
    }

    private static void Near(double actual, double expected, double tolerance, string message)
    {
        Check(Math.Abs(actual - expected) <= tolerance, $"{message}: expected {expected}, got {actual}");
    }

    private static void Drag(Thumb thumb, double horizontal, double vertical)
    {
        thumb.RaiseEvent(new DragStartedEventArgs(0, 0) { RoutedEvent = Thumb.DragStartedEvent });
        thumb.RaiseEvent(new DragDeltaEventArgs(horizontal, vertical) { RoutedEvent = Thumb.DragDeltaEvent });
        thumb.RaiseEvent(new DragCompletedEventArgs(horizontal, vertical, false) { RoutedEvent = Thumb.DragCompletedEvent });
    }

    private static void TestStorage()
    {
        string library = Path.Combine(root, "library");
        var store = new LibraryStore(library);
        Check(Directory.Exists(library), "Creates library directory on first use");
        Check(store.LoadPlaylists().Count == 0, "Empty initial library");
        Check(store.LoadSettings() is { InfoExpanded: true, ShowLyrics: true },
            "Information and lyrics default to shown for a new library");
        var settings = new PlayerSettings { RawChannels = 2, RawSampleRate = 44100, Volume = 0.32, Mode = PlaybackMode.Shuffle };
        store.SaveSettings(settings);
        var restored = store.LoadSettings();
        Check(restored.RawChannels == 2 && restored.RawSampleRate == 44100 && restored.Volume == 0.32 &&
            restored.Mode == PlaybackMode.Shuffle, "Settings round trip");
        var playlist = new Playlist { Name = "Listening A/B \u6d4b\u8bd5", Tracks = [new Track { FilePath = stereo }] };
        store.Save(playlist);
        var loaded = store.LoadPlaylists().Single();
        Check(loaded.Id == playlist.Id && loaded.Name == playlist.Name && loaded.Tracks.Single().FilePath == stereo, "Playlist round trip");
        Check(loaded.Tracks.Single().Sequence == 1, "Sequence numbers restored");
        playlist.Name = "Renamed";
        store.Save(playlist);
        Check(store.LoadPlaylists().Single().Name == "Renamed", "Rename persisted without creating another file");
        Check(!Directory.EnumerateFiles(library, "*.tmp").Any(), "No temporary persistence files remain");
        string invalid = Path.Combine(library, $"{Guid.NewGuid():N}.playlist.json");
        File.WriteAllText(invalid, "{ invalid");
        Check(store.LoadPlaylists().Count == 1 && store.Warnings.Count == 1, "Malformed playlist warned and valid list retained");
        Check(File.Exists(invalid), "Malformed playlist is never deleted");
        store.Delete(playlist);
        Check(store.LoadPlaylists().Count == 0 && File.Exists(stereo), "Deleting playlist preserves audio");
        settings.RawChannels = 3;
        bool rejected = false;
        try { store.SaveSettings(settings); } catch (InvalidDataException) { rejected = true; }
        Check(rejected, "Invalid raw format rejected");
        Check(store.LoadSettings().RawChannels == 2, "Failed save preserves prior settings");
        settings.RawChannels = 2;
        settings.Theme = AppTheme.Dark;
        settings.Accent = AccentScheme.Purple;
        settings.Mode = PlaybackMode.SingleFile;
        store.SaveSettings(settings);
        restored = store.LoadSettings();
        Check(restored.Theme == AppTheme.Dark && restored.Accent == AccentScheme.Purple &&
            restored.Mode == PlaybackMode.SingleFile, "Appearance and single-file mode persist");
        File.WriteAllText(Path.Combine(library, "settings.json"), "{\"Mode\":2,\"Volume\":0.5}");
        restored = store.LoadSettings();
        Check(restored.Mode == PlaybackMode.Shuffle && restored.Theme == AppTheme.System &&
            restored.Accent == AccentScheme.Blue && restored.Layout is null &&
            restored.InfoExpanded && restored.ShowLyrics, "Old settings default to expanded information and visible lyrics");
        settings.Theme = (AppTheme)99;
        rejected = false;
        try { store.SaveSettings(settings); } catch (InvalidDataException) { rejected = true; }
        Check(rejected, "Unknown appearance settings rejected");
        settings.Theme = AppTheme.Light;
        settings.Layout = new WindowLayout { Width = 0, Height = 780 };
        rejected = false;
        try { store.SaveSettings(settings); } catch (InvalidDataException) { rejected = true; }
        Check(rejected, "Invalid saved window geometry rejected");
        settings.Layout.Width = 1180;
        settings.Layout.FilePanelFraction = double.NaN;
        rejected = false;
        try { store.SaveSettings(settings); } catch (InvalidDataException) { rejected = true; }
        Check(rejected, "Invalid saved panel proportions rejected");
        File.WriteAllText(Path.Combine(library, "settings.json"), "{ broken settings");
        Check(store.LoadSettings().RawSampleRate == 16000, "Malformed settings use defaults");
        Check(Directory.EnumerateFiles(library, "settings.json.invalid-*.bak").Count() == 1, "Malformed settings preserved in backup");
        Console.WriteLine("Storage passed.");
    }

    private static void TestOrder()
    {
        var ids = Enumerable.Range(0, 5).Select(_ => Guid.NewGuid()).ToArray();
        var order = new PlaybackOrder(new Random(42));
        order.Select(ids[0]);
        Check(order.Next(ids, ids[0], PlaybackMode.InOrder) == ids[1], "Ordered next");
        Check(order.Previous(ids, ids[1], PlaybackMode.InOrder) == ids[0], "Ordered previous");
        Check(order.Next(ids, ids[^1], PlaybackMode.InOrder, true) is null, "In-order stops at end");
        Check(order.Next(ids, ids[^1], PlaybackMode.ListLoop, true) == ids[0], "List loops");
        Check(order.Next(ids, ids[2], PlaybackMode.RepeatOne, true) == ids[2], "Repeat-one repeats on end");
        Check(order.Next(ids, ids[2], PlaybackMode.RepeatOne) == ids[3], "Manual next exits repeat-one track");
        Check(order.Next(ids, ids[1], PlaybackMode.SingleFile, true) is null, "One file only stops before the next track");
        Check(order.Next(ids, ids[1], PlaybackMode.SingleFile) == ids[2], "One file only permits manual next");
        order.Reset();
        order.Select(ids[0]);
        var visited = new HashSet<Guid> { ids[0] };
        Guid current = ids[0];
        for (int i = 1; i < ids.Length; i++) {
            current = order.Next(ids, current, PlaybackMode.Shuffle)!.Value;
            Check(visited.Add(current), "Shuffle does not repeat in one cycle");
        }
        Check(visited.Count == ids.Length, "Shuffle visits every track");
        for (int cycle = 0; cycle < 3; cycle++) {
            visited.Clear();
            for (int i = 0; i < ids.Length; i++) {
                Guid next = order.Next(ids, current, PlaybackMode.Shuffle)!.Value;
                Check(next != current && visited.Add(next), "A full reshuffled cycle has no repetitions");
                current = next;
            }
            Check(visited.Count == ids.Length, "Every subsequent shuffle cycle includes every file");
        }
        Guid last = current;
        Guid previous = order.Previous(ids, current, PlaybackMode.Shuffle)!.Value;
        Check(previous != current, "Shuffle previous follows actual history");
        Check(order.Next(ids, previous, PlaybackMode.Shuffle) == last, "Shuffle forward restores history");
        for (int i = 0; i < 30; i++) {
            Guid next = order.Next(ids, current, PlaybackMode.Random)!.Value;
            Check(next != current, "Random does not immediately repeat");
            current = next;
        }
        Check(order.Next([], null, PlaybackMode.ListLoop) is null, "Empty list safe");
        Check(order.Next([ids[0]], ids[0], PlaybackMode.Shuffle) == ids[0], "Single-track shuffle safe");
        Check(TimeText.Format(3661) == "1:01:01", "Hour time display");
        Console.WriteLine("Playback ordering passed.");
    }

    private static async Task TestPcmAsync()
    {
        var settings = new PlayerSettings { RawSampleRate = 44100, RawChannels = 2 };
        var track = new Track { FilePath = raw };
        PcmWave.ReadMetadata(track, settings);
        Check(track.Channels == 2 && track.SampleRate == 44100 && track.BitsPerSample == 16, "Stereo raw format");
        Near(track.DurationSeconds, 2, 0.001, "Stereo raw duration");
        string wrapped = Path.Combine(root, "wrapped.wav");
        await PcmWave.WrapRawAsync(raw, wrapped, settings, CancellationToken.None);
        byte[] bytes = File.ReadAllBytes(wrapped);
        Check(bytes.AsSpan(44).SequenceEqual(File.ReadAllBytes(raw)), "Raw wrapping preserves interleaved stereo samples");
        var wave = new Track { FilePath = wrapped };
        PcmWave.ReadMetadata(wave, settings);
        Check(wave.Channels == 2 && wave.SampleRate == 44100, "Stereo WAV metadata");
        Near(wave.DurationSeconds, 2, 0.001, "Stereo WAV duration");
        foreach (int bits in new[] { 8, 16, 24, 32 }) {
            settings.RawBitsPerSample = bits;
            settings.RawSampleRate = 16000;
            foreach (int channels in new[] { 1, 2 }) {
                settings.RawChannels = channels;
                string source = Path.Combine(root, $"raw-{bits}-{channels}.raw");
                File.WriteAllBytes(source, new byte[16000 * channels * bits / 8]);
                string dest = source + ".wav";
                await PcmWave.WrapRawAsync(source, dest, settings, CancellationToken.None);
                var result = new Track { FilePath = dest };
                PcmWave.ReadMetadata(result, settings);
                Check(result.Channels == channels && result.BitsPerSample == bits, $"Raw {bits}-bit {channels}-channel header");
                Near(result.DurationSeconds, 1, 0.001, "Raw duration for selected format");
            }
        }
        string odd = Path.Combine(root, "odd.raw");
        File.WriteAllBytes(odd, [128, 128, 128]);
        settings.RawBitsPerSample = 8;
        settings.RawChannels = 1;
        await PcmWave.WrapRawAsync(odd, odd + ".wav", settings, CancellationToken.None);
        Check(new FileInfo(odd + ".wav").Length == 48, "Odd-length 8-bit PCM RIFF padding");
        settings.RawBitsPerSample = 16;
        bool rejected = false;
        try { await PcmWave.WrapRawAsync(odd, odd + ".invalid.wav", settings, CancellationToken.None); }
        catch (InvalidDataException) { rejected = true; }
        Check(rejected, "Incomplete raw frames rejected");
        Check(!File.Exists(odd + ".invalid.wav"), "Failed raw conversion removes partial output");
        Console.WriteLine("PCM and stereo preservation passed.");
    }

    private static async Task TestImportAndHandoffAsync()
    {
        var settings = new PlayerSettings { RawSampleRate = 44100, RawChannels = 2 };
        var result = await TrackImporter.ImportAsync([stereo, raw, mp3, wma, stereo, "bad.txt", Path.Combine(root, "missing.wav")], [], settings);
        Check(result.Tracks.Count == 4, "All four supported formats imported, duplicate skipped");
        Check(result.Warnings.Count == 2, "Unsupported and missing files reported");
        foreach (Track track in result.Tracks) {
            Check(track.Channels == 2, $"{track.Format} metadata identifies stereo");
            Near(track.DurationSeconds, 2, 0.3, $"{track.Format} metadata duration");
            var start = WinsapLauncher.CreateStartInfo(@"C:\apps\winsap.exe", track.FilePath);
            Check(start.ArgumentList.Count == 1 && start.ArgumentList[0] == track.FileName,
                $"{track.Format} handoff uses the original filename, including spaces");
            Check(start.WorkingDirectory == Path.GetDirectoryName(track.FilePath), "WinSap uses the original file directory");
            Check(Path.Combine(start.WorkingDirectory, start.ArgumentList[0]) == track.FilePath,
                $"{track.Format} handoff resolves to the original file, not a converted copy");
        }
        Check(!Directory.Exists(Path.Combine(root, "analysis")), "Handoff creates no analysis-copy directory");
        string tagged = Path.Combine(root, "tagged stereo.wav");
        byte[] audio = File.ReadAllBytes(raw);
        using (var wave = new FileStream(tagged, FileMode.Create, FileAccess.ReadWrite)) {
            PcmWave.WriteHeader(wave, audio.Length, 44100, 2, 16);
            wave.Write(audio);
            using var writer = new BinaryWriter(wave, Encoding.ASCII, true);
            using var tags = new MemoryStream();
            using (var tagWriter = new BinaryWriter(tags, Encoding.ASCII, true)) {
                tagWriter.Write("INFO"u8);
                foreach (var tag in new[] { ("INAM", "Listening title"), ("IART", "Listening artist"), ("IPRD", "Listening album") }) {
                    byte[] value = Encoding.ASCII.GetBytes(tag.Item2 + "\0");
                    tagWriter.Write(Encoding.ASCII.GetBytes(tag.Item1));
                    tagWriter.Write(value.Length);
                    tagWriter.Write(value);
                    if (value.Length % 2 != 0) tagWriter.Write((byte)0);
                }
            }
            writer.Write("LIST"u8);
            writer.Write((int)tags.Length);
            writer.Write(tags.ToArray());
            wave.Position = 4;
            writer.Write(checked((uint)(wave.Length - 8)));
        }
        var taggedResult = await TrackImporter.ImportAsync([tagged], [], settings);
        Track taggedTrack = taggedResult.Tracks.Single();
        Check(taggedTrack.Title == "Listening title", "Embedded title read");
        Check(taggedTrack.Artist == "Listening artist", "Embedded artist read");
        Check(taggedTrack.Album == "Listening album", "Embedded album read");
        Console.WriteLine("Metadata and unchanged original-file handoff passed.");
    }

    private static async Task TestStartupLatencyAsync()
    {
        string longWave = Path.Combine(root, "one-hour-stereo.wav");
        using (var stream = File.Create(longWave)) {
            long dataLength = 48000L * 2 * 2 * 3600;
            MarkSparse(stream);
            PcmWave.WriteHeader(stream, dataLength, 48000, 2, 16);
            stream.SetLength(44 + dataLength);
        }
        string longRaw = Path.Combine(root, "over-four-GB-stereo.raw");
        using (var stream = File.Create(longRaw)) {
            MarkSparse(stream);
            stream.SetLength(0x100100000L);
        }
        var initialization = Stopwatch.StartNew();
        using var player = new PlaybackService();
        await player.InitializeAsync().WaitAsync(TimeSpan.FromSeconds(10));
        Check(player.InitializationError is null, "Audio output initialized: " + player.InitializationError);
        Console.WriteLine($"Audio endpoint preparation at app startup: {initialization.Elapsed.TotalMilliseconds:0} ms");
        player.SetVolume(0);
        string? failure = null;
        player.Failed += (_, message) => failure = message;
        var settings = new PlayerSettings { RawSampleRate = 48000, RawChannels = 2 };
        foreach (string path in new[] { stereo, longWave, longRaw, stereo, mp3, wma }) {
            var timer = Stopwatch.StartNew();
            var imported = await TrackImporter.ImportAsync([path], [], settings);
            Console.WriteLine($"Import latency ({Path.GetFileName(path)}): {timer.Elapsed.TotalMilliseconds:0} ms");
            Check(imported.Tracks.Count == 1, "Latency fixture imported");
            timer.Restart();
            await player.OpenAsync(imported.Tracks[0], settings).WaitAsync(TimeSpan.FromSeconds(5));
            await WaitAsync(() => player.Position > 0 || failure is not null, 5000);
            Check(failure is null, "Latency fixture plays: " + failure);
            Console.WriteLine($"First playback cursor ({Path.GetFileName(path)}): {timer.Elapsed.TotalMilliseconds:0} ms");
            Console.WriteLine("Native startup stages: " + player.StartupDiagnostic);
            Check(timer.Elapsed.TotalMilliseconds < 500, "First audio clock advances within 500 ms for " + Path.GetFileName(path));
            ulong readAheadLimit = (ulong)imported.Tracks[0].SampleRate * 2 * 4 * 2 + 128 * 1024;
            Check(player.BytesRead < readAheadLimit, "Decode-ahead stays bounded independently of file length");
            if (path == longWave || path == longRaw) {
                double target = player.Duration - 1;
                timer.Restart();
                player.Seek(target);
                await WaitAsync(() => !player.HasPendingCommand, 1000);
                Near(player.Position, target, 0.15, "Long-file native seek reaches the requested position");
                Check(timer.Elapsed.TotalMilliseconds < 250, "Long-file seek is bounded and prompt");
            }
            player.Close();
        }
    }

    private static void MarkSparse(FileStream stream)
    {
        Check(DeviceIoControl(stream.SafeFileHandle, 0x900c4, IntPtr.Zero, 0,
            IntPtr.Zero, 0, out _, IntPtr.Zero), "Create sparse large-file latency fixture");
    }

    private static async Task TestPlaybackAsync()
    {
        var settings = new PlayerSettings { RawSampleRate = 44100, RawChannels = 2 };
        using var player = new PlaybackService();
        player.SetVolume(0);
        string? failure = null;
        player.Failed += (_, message) => failure = message;
        bool ended = false;
        player.Ended += (_, _) => ended = true;
        foreach (string path in new[] { stereo, raw, mp3, wma }) {
            var track = new Track { FilePath = path };
            await player.OpenAsync(track, settings);
            await WaitAsync(() => !player.IsOpening || failure is not null, 10000);
            Check(failure is null, "Media engine opens " + Path.GetExtension(path) + ": " + failure);
            Check(player.IsPlaying && track.IsPlaying, "Playback starts for " + track.Format);
            Check(track.Channels == 2 && track.SampleRate == 44100, "Native source retains stereo and sample rate for " + track.Format);
            Near(player.Duration, 2, 0.3, "Media duration for " + track.Format);
            await Task.Delay(180);
            Check(player.Position > 0, "Playback cursor advances");
            player.Toggle();
            await WaitAsync(() => !player.HasPendingCommand, 1000);
            double paused = player.Position;
            await Task.Delay(150);
            Near(player.Position, paused, 0.08, "Pause holds cursor");
            Check(!player.IsPlaying && !track.IsPlaying, "Pause state");
            player.Seek(0.6);
            await WaitAsync(() => !player.HasPendingCommand, 1000);
            Check(failure is null, "Native seek succeeds for " + track.Format + ": " + failure);
            Near(player.Position, 0.6, 0.1, "Position seeking");
            player.Toggle();
            Check(player.IsPlaying, "Resume");
            player.Stop();
            await WaitAsync(() => !player.HasPendingCommand, 1000);
            Check(!player.IsPlaying, "Stop state");
            Near(player.Position, 0, 0.08, "Stop rewinds");
            ended = false;
            player.Seek(player.Duration - 0.2);
            await WaitAsync(() => !player.HasPendingCommand, 1000);
            player.Toggle();
            await WaitAsync(() => ended || failure is not null, 5000);
            Check(failure is null && ended && !player.IsPlaying, "Native decoder/converter drains at end of " + track.Format + ": " + failure);
            Check(player.Underruns == 0, "Buffered playback completes without endpoint starvation for " + track.Format);
        }
        foreach (int bits in new[] { 8, 16, 24, 32 }) {
            foreach (int channels in new[] { 1, 2 }) {
                var format = new PlayerSettings { RawSampleRate = 16000, RawChannels = channels, RawBitsPerSample = bits };
                foreach (string extension in new[] { ".raw", ".raw.wav" }) {
                    var track = new Track { FilePath = Path.Combine(root, $"raw-{bits}-{channels}" + extension) };
                    await player.OpenAsync(track, format).WaitAsync(TimeSpan.FromSeconds(3));
                    Check(failure is null && player.IsPlaying, $"Actual {channels}-channel {bits}-bit {track.Format} playback: {failure}");
                    Check(track.SampleRate == 16000 && track.Channels == channels && track.BitsPerSample == bits,
                        "Native PCM source properties survive device-format conversion");
                    Near(player.Duration, 1, 0.1, $"PCM {bits}-bit playback duration");
                    player.Stop();
                }
            }
        }
        string floating = Path.Combine(root, "float32-stereo.wav");
        using (var writer = new BinaryWriter(File.Create(floating))) {
            int dataLength = 16000 * 2 * 4;
            writer.Write("RIFF"u8);
            writer.Write(50 + dataLength);
            writer.Write("WAVEfmt "u8);
            writer.Write(18);
            writer.Write((ushort)3);
            writer.Write((ushort)2);
            writer.Write(16000);
            writer.Write(16000 * 2 * 4);
            writer.Write((ushort)8);
            writer.Write((ushort)32);
            writer.Write((ushort)0);
            writer.Write("fact"u8);
            writer.Write(4);
            writer.Write(16000);
            writer.Write("data"u8);
            writer.Write(dataLength);
            writer.Write(new byte[dataLength]);
        }
        string extensible = Path.Combine(root, "extensible-stereo.wav");
        byte[] header = File.ReadAllBytes(Path.Combine(root, "raw-24-2.raw.wav"))[..44];
        BitConverter.GetBytes(BitConverter.ToUInt32(header, 4) + 24).CopyTo(header, 4);
        BitConverter.GetBytes(40).CopyTo(header, 16);
        BitConverter.GetBytes((ushort)0xfffe).CopyTo(header, 20);
        using (var writer = new BinaryWriter(File.Create(extensible))) {
            writer.Write(header, 0, 36);
            writer.Write((ushort)22);
            writer.Write((ushort)24);
            writer.Write(3u);
            writer.Write(new Guid("00000001-0000-0010-8000-00aa00389b71").ToByteArray());
            writer.Write(header, 36, 8);
            writer.Write(File.ReadAllBytes(Path.Combine(root, "raw-24-2.raw")));
        }
        foreach (var fixture in new[] { (floating, 32), (extensible, 24) }) {
            var track = new Track { FilePath = fixture.Item1 };
            await player.OpenAsync(track, settings).WaitAsync(TimeSpan.FromSeconds(3));
            Check(failure is null && player.IsPlaying, "Native float/extensible WAV plays: " + failure);
            Check(track.Channels == 2 && track.SampleRate == 16000 && track.BitsPerSample == fixture.Item2,
                "Native float/extensible WAV source metadata");
            Near(player.Duration, 1, 0.1, "Native float/extensible WAV duration");
        }
        ended = false;
        await player.OpenAsync(new Track { FilePath = stereo }, settings);
        await WaitAsync(() => !player.IsOpening, 10000);
        player.Seek(1.85);
        await WaitAsync(() => ended, 5000);
        Check(!player.IsPlaying, "Natural completion event");
        Task first = player.OpenAsync(new Track { FilePath = raw }, settings);
        Task second = player.OpenAsync(new Track { FilePath = stereo }, settings);
        await Task.WhenAll(first, second);
        await WaitAsync(() => !player.IsOpening, 10000);
        Check(player.Current?.FilePath == stereo, "Rapid track change cancels old raw request");
        Task pending = player.OpenAsync(new Track { FilePath = raw }, settings);
        player.Close();
        await pending;
        Check(player.Current is null && !player.IsPlaying && !player.IsOpening, "Closing cancels pending opening");
        failure = null;
        await player.OpenAsync(new Track { FilePath = Path.Combine(root, "does-not-exist.wav") }, settings)
            .WaitAsync(TimeSpan.FromSeconds(3));
        Check(failure is not null && player.Current is null, "Missing-file playback fails explicitly");
        failure = null;
        string corrupt = Path.Combine(root, "corrupt.wav");
        File.WriteAllText(corrupt, "not a wave file");
        await player.OpenAsync(new Track { FilePath = corrupt }, settings).WaitAsync(TimeSpan.FromSeconds(3));
        Check(failure is not null && player.Current is null, "Corrupt audio fails explicitly");
        failure = null;
        await player.OpenAsync(new Track { FilePath = stereo }, settings).WaitAsync(TimeSpan.FromSeconds(3));
        Check(failure is null && player.IsPlaying, "Native engine recovers after file-open/decode errors");
        for (int i = 0; i < 12; i++) {
            double target = i % 2 == 0 ? 1.2 : 0.2;
            player.Seek(target);
            await WaitAsync(() => !player.HasPendingCommand, 1000);
            Near(player.Position, target, 0.15, "Repeated native seeking");
        }
        await player.OpenAsync(new Track { FilePath = stereo }, settings, autoPlay: false);
        Check(!player.IsPlaying && !player.IsOpening && player.Position == 0, "Open without autoplay");
        player.Toggle();
        await WaitAsync(() => !player.HasPendingCommand, 1000);
        Check(player.IsPlaying, "Play after non-autoplay open");
        Console.WriteLine("Actual WAV/RAW/MP3/WMA playback, pause, seek, stop, and completion passed.");
    }

    private static string CreateArtworkFixture()
    {
        byte[] pixels = new byte[96 * 64 * 4];
        for (int i = 0; i < pixels.Length; i += 4) {
            pixels[i] = 78;
            pixels[i + 1] = 160;
            pixels[i + 2] = 34;
            pixels[i + 3] = 255;
        }
        var image = BitmapSource.Create(96, 64, 96, 96, PixelFormats.Bgra32, null, pixels, 96 * 4);
        var encoder = new PngBitmapEncoder();
        encoder.Frames.Add(BitmapFrame.Create(image));
        using var png = new MemoryStream();
        encoder.Save(png);
        byte[] picture = [0, .. Encoding.ASCII.GetBytes("image/png"), 0, 3, 0, .. png.ToArray()];
        string path = Path.Combine(root, "embedded-cover.mp3");
        MediaFixtures.WriteId3(path, mp3, "APIC", picture);
        return path;
    }

    private static double Contrast(Color first, Color second)
    {
        static double Luminance(Color color)
        {
            static double Linear(byte value)
            {
                double channel = value / 255d;
                return channel <= 0.04045 ? channel / 12.92 : Math.Pow((channel + 0.055) / 1.055, 2.4);
            }
            return 0.2126 * Linear(color.R) + 0.7152 * Linear(color.G) + 0.0722 * Linear(color.B);
        }
        double a = Luminance(first), b = Luminance(second);
        return (Math.Max(a, b) + 0.05) / (Math.Min(a, b) + 0.05);
    }

    private static RenderTargetBitmap Capture(Window window, string name)
    {
        string path = Path.GetFullPath(Path.Combine(AppContext.BaseDirectory, @"..\..\..\..\..\artifacts", name));
        Directory.CreateDirectory(Path.GetDirectoryName(path)!);
        window.UpdateLayout();
        var image = new RenderTargetBitmap((int)window.ActualWidth, (int)window.ActualHeight, 96, 96, PixelFormats.Pbgra32);
        image.Render(window);
        var encoder = new PngBitmapEncoder();
        encoder.Frames.Add(BitmapFrame.Create(image));
        using var file = File.Create(path);
        encoder.Save(file);
        return image;
    }

    private static async Task TestAppearanceAndArtworkAsync()
    {
        string coverPath = CreateArtworkFixture();
        byte[] original = File.ReadAllBytes(coverPath);
        ArtworkResult artwork = await Artwork.LoadAsync(coverPath).WaitAsync(TimeSpan.FromSeconds(15));
        Check(artwork.Image is { IsFrozen: true }, "Embedded MP3 picture extracted off-thread: " + artwork.Warning);
        var converted = new FormatConvertedBitmap(artwork.Image!, PixelFormats.Bgra32, null, 0);
        byte[] center = new byte[4];
        converted.CopyPixels(new Int32Rect(converted.PixelWidth / 2, converted.PixelHeight / 2, 1, 1), center, 4, 0);
        Check(Math.Abs(center[1] - 160) < 20 && Math.Abs(center[2] - 34) < 20,
            "Displayed cover is the embedded image, not a generic file icon");
        Check(File.ReadAllBytes(coverPath).SequenceEqual(original), "Artwork extraction never changes the source file");
        Check((await Artwork.LoadAsync(raw)).Image is null, "Raw audio has no cover placeholder");
        Check((await Artwork.LoadAsync(mp3)).Image is null, "Untagged MP3 has no generic cover placeholder");
        using (var canceled = new CancellationTokenSource()) {
            canceled.Cancel();
            bool observed = false;
            try { await Artwork.LoadAsync(coverPath, canceled.Token); }
            catch (OperationCanceledException) { observed = true; }
            Check(observed, "Obsolete artwork requests can be canceled");
        }
        var store = new LibraryStore(Path.Combine(root, "Appearance library"));
        var playlist = new Playlist { Name = "Artwork and appearance", Tracks = [
            new Track { FilePath = coverPath, Title = "Embedded album picture", Artist = "Listening artist", Album = "Listening album" },
            new Track { FilePath = raw }
        ] };
        playlist.Renumber();
        store.Save(playlist);
        var window = new MainWindow(store);
        window.Show();
        window.VolumeSlider.Value = 0;
        await window.ArtworkLoading.WaitAsync(TimeSpan.FromSeconds(10));
        window.UpdateLayout();
        Check(window.ModeChoices[0].Mode == PlaybackMode.SingleFile && window.ModeChoices.Count == 6,
            "One file only is the first mode and both random modes remain available");
        Check(!Descendants<TextBlock>(window).Any(t => t.Text == "File information"), "Redundant information heading removed");
        Check(window.InfoLines.Children.Count == 4 && window.CoverFrame.IsVisible, "Four info lines and cover displayed");
        Near(window.CoverFrame.ActualWidth, window.CoverFrame.ActualHeight, 0.5, "Cover is square");
        Near(window.CoverFrame.ActualHeight, window.InfoLines.ActualHeight, 0.5, "Cover fits all four information lines");
        Near(window.CoverFrame.TranslatePoint(new Point(), window).Y, window.InfoLines.TranslatePoint(new Point(), window).Y,
            0.5, "Cover top aligns with the first information line");
        foreach (AppTheme theme in Enum.GetValues<AppTheme>()) {
            foreach (AccentScheme accent in Enum.GetValues<AccentScheme>()) {
                Appearance.Apply(theme, accent);
                await Task.Delay(20);
                window.UpdateLayout();
                var resources = Application.Current.Resources;
                Color accentColor = ((SolidColorBrush)resources["AccentText"]).Color;
                Color selectionColor = ((SolidColorBrush)resources["Selection"]).Color;
                Color textColor = ((SolidColorBrush)resources["Text"]).Color;
                foreach (var button in Descendants<Button>(window).Where(b => b.Style == resources["TransportButton"])) {
                    Check(((SolidColorBrush)button.Background).Color.A == 0 &&
                        ((SolidColorBrush)button.Foreground).Color == accentColor, "Transport uses accent lines without a colored background");
                }
                foreach (var slider in new[] { window.PositionSlider, window.VolumeSlider }) {
                    var track = (System.Windows.Controls.Primitives.Track)slider.Template.FindName("PART_Track", slider);
                    var marker = (System.Windows.Shapes.Ellipse)track.Thumb.Template.FindName("Marker", track.Thumb);
                    Check(((SolidColorBrush)track.DecreaseRepeatButton.Background).Color == accentColor &&
                        ((SolidColorBrush)marker.Fill).Color == accentColor, "Slider progress and position marker follow the selected accent");
                }
                Check(((SolidColorBrush)window.FileGrid.Background).Color == ((SolidColorBrush)resources["Surface"]).Color,
                    "File panel follows live light/dark palette");
                var row = (DataGridRow)window.FileGrid.ItemContainerGenerator.ContainerFromIndex(0);
                Check(((SolidColorBrush)row.Background).Color == selectionColor, "Selected file follows chosen color scheme");
                Check(Contrast(accentColor, ((SolidColorBrush)resources["HeaderBackground"]).Color) >= 3 &&
                    Contrast(textColor, selectionColor) >= 4.5, "Transport icons and selected files remain readable in every scheme");
                var toggle = Descendants<System.Windows.Controls.Primitives.ToggleButton>(window.ModeBox).Single();
                var chrome = (Border)toggle.Template.FindName("ButtonBorder", toggle);
                Near(chrome.ActualWidth, window.ModeBox.ActualWidth, 1, "Mode selector chrome fills the entire control");
                Check(Contrast(((SolidColorBrush)window.ModeBox.Foreground).Color, ((SolidColorBrush)chrome.Background).Color) >= 4.5,
                    "Closed playback mode selector stays readable in every theme");
                if (theme != AppTheme.System) Check(Appearance.IsDark == (theme == AppTheme.Dark), "Explicit theme overrides system");
            }
        }
        Check(Appearance.ResolveDark(AppTheme.System, true) && !Appearance.ResolveDark(AppTheme.System, false),
            "Follow system responds to both Windows app themes");
        window.ModeBox.SelectedValue = PlaybackMode.SingleFile;
        Click(window.PlayButton);
        await WaitAsync(() => window.PlaybackState == "Playing", 10000);
        await WaitAsync(() => window.Status == "End of file", 5000);
        Check(window.PlaybackState == "Stopped" && window.NowPlaying.Contains("embedded-cover.mp3"),
            "One file only stops at the real end without advancing or repeating");
        var completion = new TaskCompletionSource();
        _ = window.Dispatcher.BeginInvoke(() => {
            try {
                var dialog = Application.Current.Windows.OfType<SettingsDialog>().Single();
                dialog.ThemeBox.SelectedValue = "Dark";
                dialog.AccentBox.SelectedItem = AccentScheme.Purple;
                dialog.UpdateLayout();
                var rateEditor = (TextBox)dialog.RateBox.Template.FindName("PART_EditableTextBox", dialog.RateBox);
                Check(rateEditor.IsVisible && rateEditor.ActualWidth > 50 && rateEditor.Text == dialog.RateBox.Text &&
                    !string.IsNullOrWhiteSpace(rateEditor.Text), "Editable sample rate stays visible in dark settings");
                Check(Contrast(((SolidColorBrush)rateEditor.Foreground).Color,
                    ((SolidColorBrush)Application.Current.Resources["Surface"]).Color) >= 4.5,
                    "Editable sample rate remains readable in dark settings");
                Capture(dialog, "settings-dark.png");
                Click(Descendants<Button>(dialog).Single(b => Equals(b.Content, "Save")));
                completion.SetResult();
            }
            catch (Exception ex) {
                completion.SetException(ex);
                Application.Current.Windows.OfType<SettingsDialog>().FirstOrDefault()?.Close();
            }
        });
        var options = Descendants<Menu>(window).First().Items.OfType<MenuItem>().Single(m => Equals(m.Header, "_Options"));
        options.Items.OfType<MenuItem>().Single(m => Equals(m.Header, "_Appearance..."))
            .RaiseEvent(new RoutedEventArgs(MenuItem.ClickEvent));
        await completion.Task;
        Check(store.LoadSettings().Theme == AppTheme.Dark && store.LoadSettings().Accent == AccentScheme.Purple &&
            Appearance.IsDark, "Appearance settings UI applies and saves theme and accent");
        window.ModeBox.IsDropDownOpen = true;
        await Task.Delay(50);
        Check(window.ModeBox.ItemContainerGenerator.ContainerFromIndex(0) is ComboBoxItem,
            "The themed playback-mode dropdown still opens and displays its choices");
        window.ModeBox.IsDropDownOpen = false;
        Capture(window, "appearance-dark.png");
        window.SelectedTrack = window.Playlists[0].Tracks[1];
        await window.ArtworkLoading;
        window.UpdateLayout();
        Check(window.CoverArt is null && !window.CoverFrame.IsVisible, "No-art selection clears the picture and its space");
        window.SelectedTrack = window.Playlists[0].Tracks[0];
        Task previous = window.ArtworkLoading;
        window.SelectedTrack = window.Playlists[0].Tracks[1];
        await previous;
        Check(window.CoverArt is null, "A late artwork result cannot overwrite a newer file selection");
        window.Close();
        var reopened = new MainWindow(new LibraryStore(store.Root));
        reopened.Show();
        await reopened.ArtworkLoading;
        Check(reopened.Settings.Theme == AppTheme.Dark && reopened.Settings.Accent == AccentScheme.Purple &&
            Appearance.IsDark, "Restart restores appearance preferences");
        Appearance.Apply(AppTheme.Light, AccentScheme.Blue);
        Capture(reopened, "appearance-light.png");
        reopened.Close();
        Console.WriteLine("Single-file playback, embedded artwork geometry/cancellation, all theme/accent combinations and persistence passed.");
    }

    private static async Task TestWindowLayoutAsync()
    {
        var store = new LibraryStore(Path.Combine(root, "Window layout library"));
        var window = new MainWindow(store) {
            WindowStartupLocation = WindowStartupLocation.Manual, Left = 30, Top = 30, Width = 1050, Height = 710
        };
        window.Show();
        await Task.Delay(100);
        window.UpdateLayout();
        double oldPlaylistWidth = window.PlaylistColumn.ActualWidth;
        double oldFileHeight = window.FilePanelRow.ActualHeight;
        Drag(Descendants<GridSplitter>(window).Single(s => Grid.GetColumn(s) == 1), 30, 0);
        Drag(Descendants<GridSplitter>(window).Single(s => Grid.GetRow(s) == 1), 0, -25);
        window.UpdateLayout();
        Check(window.PlaylistColumn.ActualWidth > oldPlaylistWidth &&
            window.FilePanelRow.ActualHeight < oldFileHeight, "Both real panel dividers can be dragged");
        double playlistWidth = window.PlaylistColumn.ActualWidth;
        double fileHeight = window.FilePanelRow.ActualHeight;
        Rect bounds = new(window.Left, window.Top, window.ActualWidth, window.ActualHeight);
        window.Close();
        var saved = store.LoadSettings().Layout!;
        Check(saved is not null && !saved.Maximized, "Closing saves normal window placement");
        Near(saved!.PlaylistWidth, playlistWidth, 0.5, "Playlist divider saved");
        var reopened = new MainWindow(new LibraryStore(store.Root));
        reopened.Show();
        await Task.Delay(100);
        reopened.UpdateLayout();
        Near(reopened.ActualWidth, bounds.Width, 1, "Window width restored");
        Near(reopened.ActualHeight, bounds.Height, 1, "Window height restored");
        Near(reopened.Left, bounds.Left, 1, "Window horizontal position restored");
        Near(reopened.Top, bounds.Top, 1, "Window vertical position restored");
        Near(reopened.PlaylistColumn.ActualWidth, playlistWidth, 0.5, "Playlist divider restored");
        Near(reopened.FilePanelRow.ActualHeight, fileHeight, 1, "File/info divider restored");
        reopened.WindowState = WindowState.Maximized;
        await Task.Delay(100);
        reopened.Close();
        saved = store.LoadSettings().Layout!;
        Check(saved.Maximized, "Maximized state saved");
        var maximized = new MainWindow(new LibraryStore(store.Root));
        maximized.Show();
        await Task.Delay(100);
        Check(maximized.WindowState == WindowState.Maximized, "Maximized state restored");
        Near(maximized.RestoreBounds.Width, bounds.Width, 1, "Maximized window retains normal restore width");
        Near(maximized.RestoreBounds.Height, bounds.Height, 1, "Maximized window retains normal restore height");
        maximized.WindowState = WindowState.Minimized;
        await Task.Delay(100);
        maximized.Close();
        Check(store.LoadSettings().Layout!.Maximized, "Minimizing a maximized window preserves its restore state");
        var minimized = new MainWindow(new LibraryStore(store.Root));
        minimized.Show();
        await Task.Delay(100);
        Check(minimized.WindowState == WindowState.Maximized, "Closed minimized window reopens visibly maximized");
        minimized.WindowState = WindowState.Normal;
        minimized.WindowState = WindowState.Minimized;
        await Task.Delay(100);
        minimized.Close();
        Check(!store.LoadSettings().Layout!.Maximized, "Minimizing a normal window does not persist minimized state");
        var settings = store.LoadSettings();
        settings.Layout!.Left = -30000;
        settings.Layout.Top = -30000;
        store.SaveSettings(settings);
        var offscreen = new MainWindow(new LibraryStore(store.Root));
        offscreen.Show();
        await Task.Delay(100);
        Check(offscreen.WindowState == WindowState.Normal &&
            new Rect(offscreen.Left, offscreen.Top, offscreen.ActualWidth, offscreen.ActualHeight).IntersectsWith(
                new Rect(SystemParameters.VirtualScreenLeft, SystemParameters.VirtualScreenTop,
                    SystemParameters.VirtualScreenWidth, SystemParameters.VirtualScreenHeight)),
            "Off-screen saved window is brought back onto the current desktop");
        offscreen.Close();
        Console.WriteLine("Window placement, maximized/minimized restore and dragged panel separators passed.");
    }

    private static async Task TestLyricsAndRememberedTrackAsync()
    {
        var parsed = Lyrics.Parse("[ti:Test]\n[offset:250]\n[00:01.00][00:02.500]Test line\n[00:00.50]Earlier line");
        Check(parsed.IsTimed && parsed.Lines.Count == 3, "Repeated LRC timestamps produce separate timed lines");
        Near(parsed.Lines[0].Seconds!.Value, 0.25, 0.001, "LRC timestamps sorted and global offset applied");
        Check(parsed.FindLine(0.24) == -1 && parsed.FindLine(0.25) == 0 && parsed.FindLine(2.25) == 2,
            "Timed lyric lookup handles start, exact boundaries and later lines");
        Check(!Lyrics.Parse("First test line\nSecond test line").IsTimed, "Plain embedded lyrics remain manually scrollable");
        string mp3Lyrics = Path.Combine(root, "lyrics.mp3");
        string wmaLyrics = Path.Combine(root, "lyrics.wma");
        string text = string.Join("\n", Enumerable.Range(0, 80).Select(i =>
            $"[00:{i * 25 / 1000:00}.{i * 25 % 1000:000}]Test lyric line {i + 1}"));
        MediaFixtures.WriteLyrics(mp3Lyrics, mp3, text);
        MediaFixtures.WriteLyrics(wmaLyrics, wma, text);
        foreach (string path in new[] { mp3Lyrics, wmaLyrics }) {
            byte[] original = File.ReadAllBytes(path);
            var embedded = await Lyrics.LoadAsync(path).WaitAsync(TimeSpan.FromSeconds(10));
            Check(embedded.Warning is null && embedded.Lines.Count == 80 && embedded.IsTimed,
                $"Real embedded {Path.GetExtension(path)} lyrics load: {embedded.Warning}, lines={embedded.Lines.Count}");
            Check(original.SequenceEqual(File.ReadAllBytes(path)), "Reading embedded lyrics preserves original media bytes");
        }
        string sidecar = Path.ChangeExtension(mp3Lyrics, ".lrc");
        File.WriteAllText(sidecar, "[00:00.00]Sidecar test line\n[00:00.75]\u6d4b\u8bd5\u6b4c\u8bcd", Encoding.Unicode);
        Check((await Lyrics.LoadAsync(mp3Lyrics)).Lines[0].Text == "Sidecar test line", "UTF-16 LRC sidecar takes precedence over embedded lyrics");
        File.WriteAllText(sidecar, "[00:99.00]Malformed time", Encoding.UTF8);
        Check((await Lyrics.LoadAsync(mp3Lyrics)).Warning is not null, "Malformed LRC timing is reported without crashing playback");
        File.WriteAllBytes(sidecar, [255, 255, 255]);
        Check((await Lyrics.LoadAsync(mp3Lyrics)).Warning is not null, "Invalid lyric encoding is reported");
        File.WriteAllBytes(sidecar, [255, 254, 255]);
        Check((await Lyrics.LoadAsync(mp3Lyrics)).Warning is not null, "Truncated UTF-16 lyrics are reported rather than replaced");
        File.WriteAllText(sidecar, text, new UTF8Encoding(false));
        Check((await Lyrics.LoadAsync(mp3Lyrics)).Lines.Count == 80, "UTF-8 timed sidecar lyrics load");
        Check((await Lyrics.LoadAsync(raw)).Lines.Count == 0 && (await Lyrics.LoadAsync(mp3)).Lines.Count == 0,
            "Files without lyrics have no placeholder");
        using (var cancel = new CancellationTokenSource()) {
            cancel.Cancel();
            bool canceled = false;
            try { await Lyrics.LoadAsync(mp3Lyrics, cancel.Token); } catch (OperationCanceledException) { canceled = true; }
            Check(canceled, "Obsolete lyric requests can be canceled");
        }
        var store = new LibraryStore(Path.Combine(root, "Lyrics library"));
        var playlist = new Playlist { Name = "Lyrics and restored track", Tracks = [
            new Track { FilePath = mp3Lyrics }, new Track { FilePath = raw }, new Track { FilePath = wmaLyrics }
        ] };
        playlist.Renumber();
        store.Save(playlist);
        var other = new Playlist { Name = "Browsing only", Tracks = [new Track { FilePath = stereo }] };
        store.Save(other);
        var settings = store.LoadSettings();
        settings.SelectedPlaylist = playlist.Id;
        settings.Mode = PlaybackMode.SingleFile;
        settings.Volume = 0;
        store.SaveSettings(settings);
        var window = new MainWindow(store);
        window.Show();
        await window.LyricsLoading;
        Check(window.HasLyrics && window.LyricsPanel.IsVisible, "Selected MP3 lyrics appear in the info panel");
        Check(!Descendants<TextBlock>(window.LyricsPanel).Any(t => t.Text == "Lyrics"), "Lyrics have no redundant visible heading");
        var icon = BitmapDecoder.Create(new Uri("pack://application:,,,/wplayer;component/wplayer.ico"),
            BitmapCreateOptions.PreservePixelFormat, BitmapCacheOption.OnLoad);
        Check(icon.Frames.Select(f => f.PixelWidth).Order().SequenceEqual(new[] { 16, 20, 24, 32, 40, 48, 64, 96, 128, 256 }),
            "Application icon contains all small, taskbar and high-DPI sizes");
        var ring = new FormatConvertedBitmap(icon.Frames.Single(f => f.PixelWidth == 64), PixelFormats.Bgra32, null, 0);
        Color IconPixel(int x, int y)
        {
            byte[] value = new byte[4];
            ring.CopyPixels(new Int32Rect(x, y, 1, 1), value, 4, 0);
            return Color.FromArgb(value[3], value[2], value[1], value[0]);
        }
        Color green = IconPixel(14, 14), orange = IconPixel(50, 14), blue = IconPixel(14, 50), red = IconPixel(50, 50);
        Check(green.G > green.R * 1.3 && green.G > green.B * 1.3 &&
            orange.R > 200 && orange.R > orange.G * 1.1 && orange.G > orange.B * 1.2 &&
            blue.B > blue.R * 1.4 && blue.B > blue.G * 1.2 &&
            red.R > 120 && red.R > red.G * 1.5 && red.R > red.B * 1.5,
            "One ring has green, light-orange, blue and red in its four quarters");
        Color waveform = IconPixel(32, 32);
        Check(waveform.R > 200 && waveform.G < 70 && waveform.B < 70, "WinSap's red waveform remains in the ring center");
        foreach (BitmapFrame frame in icon.Frames) {
            var rgba = new FormatConvertedBitmap(frame, PixelFormats.Bgra32, null, 0);
            byte[] pixel = new byte[4];
            rgba.CopyPixels(new Int32Rect(0, 0, 1, 1), pixel, 4, 0);
            Check(pixel[3] == 0, "Icon background is transparent at size " + frame.PixelWidth);
        }
        Check(window.Icon is not null && SendMessage(new System.Windows.Interop.WindowInteropHelper(window).Handle,
            0x007F, new IntPtr(1), IntPtr.Zero) != IntPtr.Zero, "WPlayer exposes its custom icon to the native window/taskbar");
        void CheckCentered(string message)
        {
            window.UpdateLayout();
            var line = window.CurrentLyrics.Lines.Single(l => l.IsCurrent);
            var item = (ListBoxItem)window.LyricsList.ItemContainerGenerator.ContainerFromItem(line);
            var viewer = Descendants<ScrollViewer>(window.LyricsList).First();
            Near(item.TranslatePoint(new Point(0, item.ActualHeight / 2), viewer).Y,
                viewer.ViewportHeight / 2, 3, message);
        }
        Click(window.PlayButton);
        await WaitAsync(() => window.PlaybackState == "Playing", 10000);
        Click(window.PlayButton);
        window.PositionSlider.Value = 1.4;
        await TestPositionGestureAsync(window);
        window.PositionSlider.Value = 1.4;
        await Task.Delay(120);
        Check(window.CurrentLyrics.Lines.Count(l => l.IsCurrent) == 1 &&
            window.CurrentLyrics.Lines.Single(l => l.IsCurrent).Seconds >= 1.3, "Lyrics follow a real seek in the playing file");
        Check(Descendants<ScrollViewer>(window.LyricsList).First().VerticalOffset > 0, "Current timed lyric automatically scrolls into view");
        CheckCentered("Current timed lyric is centered rather than bottom-aligned after a seek");
        var active = window.CurrentLyrics.Lines.Single(l => l.IsCurrent);
        window.LyricsList.SelectedItem = active;
        window.UpdateLayout();
        var activeItem = (ListBoxItem)window.LyricsList.ItemContainerGenerator.ContainerFromItem(active);
        Check(activeItem.FontWeight == FontWeights.Bold &&
            ((SolidColorBrush)activeItem.Foreground).Color == ((SolidColorBrush)Application.Current.Resources["AccentText"]).Color &&
            ((SolidColorBrush)activeItem.Background).Color.A == 0, "Current lyric uses bold accent text without a selection background");
        Track playingTrack = window.SelectedPlaylist!.Tracks[0];
        window.SelectedTrack = window.SelectedPlaylist.Tracks[1];
        await window.LyricsLoading;
        Check(!window.HasLyrics && window.InfoTitle == window.SelectedTrack.FileName,
            "Browsing another file still shows that selected file's information");
        window.FileGrid.SelectedItems.Add(window.SelectedPlaylist.Tracks[2]);
        double pausedPosition = window.PositionSlider.Value;
        Click(window.NowPlayingButton);
        await window.LyricsLoading;
        await Task.Delay(100);
        Check(window.SelectedTrack == playingTrack && window.FileGrid.SelectedItems.Count == 1 &&
            window.FileGrid.SelectedItem == playingTrack, "Now-playing click selects only the playing file in its current playlist");
        Check(window.HasLyrics && window.CurrentLyrics.Lines.Any(l => l.IsCurrent),
            "Now-playing click restores the playing track's synchronized lyric display");
        Near(window.PositionSlider.Value, pausedPosition, 0.05, "Now-playing navigation does not restart or seek paused playback");
        Check(window.PlaybackState == "Paused", "Now-playing navigation preserves paused state");
        CheckCentered("Restored playing-file lyrics are centered at the current playback time");
        window.PositionSlider.Value = 0;
        await Task.Delay(120);
        Check(window.CurrentLyrics.Lines[0].IsCurrent, "Seeking backward returns to the first lyric");
        window.Width += 2 * window.FilePanelColumn.MinWidth - window.InfoPanel.ActualWidth;
        await Task.Delay(100);
        Near(window.InfoPanel.ActualWidth, 2 * window.FilePanelColumn.MinWidth, 0.5, "Lyrics layout reaches the exact width threshold");
        Check(Grid.GetColumn(window.LyricsPanel) == 1,
            $"Lyrics are beside metadata at exactly twice minimum panel width ({window.InfoPanel.ActualWidth:R})");
        window.Width -= 1;
        await Task.Delay(100);
        Check(Grid.GetRow(window.LyricsPanel) == 1, "Lyrics are below metadata immediately under the threshold");
        window.Width = 1800;
        await Task.Delay(100);
        window.UpdateLayout();
        Check(window.InfoPanel.ActualWidth >= 2 * window.FilePanelColumn.MinWidth &&
            Grid.GetColumn(window.LyricsPanel) == 1 && Grid.GetRow(window.LyricsPanel) == 0,
            "Lyrics move beside metadata at twice the minimum panel width");
        window.PositionSlider.Value = 1;
        await Task.Delay(120);
        CheckCentered("Current lyric is centered in the wide layout");
        Capture(window, "lyrics-wide.png");
        window.PlaylistColumn.Width = new GridLength(440);
        window.UpdateLayout();
        await Task.Delay(100);
        window.Width = window.MinWidth;
        window.Height = window.MinHeight;
        await Task.Delay(150);
        window.UpdateLayout();
        Check(Grid.GetColumn(window.LyricsPanel) == 0 && Grid.GetRow(window.LyricsPanel) == 1,
            "Narrow panel places lyrics beneath metadata");
        CheckCentered("Current lyric remains centered after resizing into the narrow layout");
        Check(window.LyricsList.TranslatePoint(new Point(0, window.LyricsList.ActualHeight), window).Y <=
            window.PlaybackControls.TranslatePoint(new Point(), window).Y,
            "Narrow minimum-height layout has room for the entire lyric viewport above playback controls");
        FrameworkElement client = (FrameworkElement)window.Content;
        foreach (var button in Descendants<Button>(window).Where(b => AutomationProperties.GetName(b) == "Add files" ||
            b.Style == Application.Current.Resources["TransportButton"])) {
            Rect rectangle = button.TransformToAncestor(client).TransformBounds(new Rect(button.RenderSize));
            Check(rectangle.Left >= 0 && rectangle.Right <= client.ActualWidth + 0.5 &&
                rectangle.Top >= 0 && rectangle.Bottom <= client.ActualHeight + 0.5,
                $"Button is fully visible at minimum dimensions: {AutomationProperties.GetName(button)}");
        }
        Capture(window, "lyrics-narrow.png");
        window.SelectedTrack = window.SelectedPlaylist!.Tracks[2];
        await window.LyricsLoading;
        Check(window.HasLyrics, "Selecting WMA displays its embedded lyrics");
        ((MenuItem)window.FileGrid.ContextMenu.Items[0]).RaiseEvent(new RoutedEventArgs(MenuItem.ClickEvent));
        await WaitAsync(() => window.PlaybackState == "Playing", 10000);
        Click(window.PlayButton);
        Check(window.NowPlaying.Contains("lyrics.wma"), "Actual WMA playback succeeds with embedded lyric metadata");
        window.SelectedPlaylist = window.Playlists.Single(p => p.Id == other.Id);
        window.SelectedTrack = other.Tracks[0];
        await window.LyricsLoading;
        Check(!window.HasLyrics && !window.LyricsPanel.IsVisible, "Browsing a track without lyrics clears the lyric pane");
        window.PositionSlider.Value = 1;
        await Task.Delay(100);
        Click(window.NowPlayingButton);
        await window.LyricsLoading;
        await Task.Delay(100);
        Check(window.SelectedPlaylist?.Id == playlist.Id && window.SelectedTrack?.Id == playlist.Tracks[2].Id &&
            window.FileGrid.SelectedItems.Count == 1 && ((Track)window.FileGrid.SelectedItem).Id == playlist.Tracks[2].Id,
            "Now-playing click switches back from another playlist and selects its playing file");
        Check(window.HasLyrics && window.CurrentLyrics.Lines.Single(l => l.IsCurrent).Seconds >= 0.9 &&
            window.InfoTitle == "lyrics.wma", "Cross-playlist navigation displays the right file information and lyric time");
        Near(window.PositionSlider.Value, 1, 0.05, "Cross-playlist navigation preserves the current playback position");
        Check(window.PlaybackState == "Paused", "Cross-playlist navigation does not resume paused playback");
        window.SelectedPlaylist = window.Playlists.Single(p => p.Id == other.Id);
        window.SelectedTrack = window.SelectedPlaylist.Tracks[0];
        window.Close();
        settings = store.LoadSettings();
        Check(settings.LastPlayedPlaylist == playlist.Id && settings.LastPlayedTrack == playlist.Tracks[2].Id,
            "Last played track persists independently of the browsed playlist");
        var reopened = new MainWindow(new LibraryStore(store.Root));
        reopened.Show();
        await reopened.LyricsLoading;
        Check(reopened.SelectedPlaylist?.Id == playlist.Id && reopened.SelectedTrack?.Id == playlist.Tracks[2].Id &&
            reopened.PlaybackState == "Stopped", "Restart restores last played song and playlist without autoplay");
        reopened.SelectedTrack = reopened.SelectedPlaylist!.Tracks[0];
        Task previous = reopened.LyricsLoading;
        reopened.SelectedTrack = reopened.SelectedPlaylist.Tracks[1];
        await previous;
        Check(!reopened.HasLyrics, "Late lyric load cannot replace a newer selection");
        reopened.Close();
        var browsedAgain = new MainWindow(new LibraryStore(store.Root));
        browsedAgain.Show();
        Check(browsedAgain.SelectedTrack?.Id == playlist.Tracks[1].Id, "Restart restores the playlist's last selected file");
        browsedAgain.Close();
        playlist.Tracks.RemoveAt(2);
        playlist.Tracks.RemoveAt(1);
        store.Save(playlist);
        var removed = new MainWindow(new LibraryStore(store.Root));
        removed.Show();
        Check(removed.SelectedTrack?.Id == playlist.Tracks[0].Id, "Removed remembered track falls back to the first remaining entry");
        removed.Close();
        Console.WriteLine("Embedded MP3/WMA and sidecar lyrics, synchronized scrolling, responsive/minimum layout and last played track passed.");
    }

    private static async Task TestNonPlaybackUiAsync()
    {
        var store = new LibraryStore(Path.Combine(root, "Non-playback UI library"));
        string path = Path.Combine(root, "navigation lyrics.mp3");
        string text = "[00:00.00]Navigation lyric one\n[00:01.00]Navigation lyric two";
        MediaFixtures.WriteLyrics(path, mp3, text);
        var first = new Playlist { Name = "Target playlist", Tracks = [
            new Track { FilePath = path }, new Track { FilePath = raw }, new Track { FilePath = wma }
        ] };
        var second = new Playlist { Name = "Browsed playlist", Tracks = [new Track { FilePath = stereo }] };
        first.Renumber();
        second.Renumber();
        store.Save(first);
        store.Save(second);
        var window = new MainWindow(store);
        window.Show();
        await Task.Delay(100);
        Check(!window.NowPlayingButton.IsEnabled, "Now-playing button is disabled without an open track");
        await TestAboutAsync(window, captureScreenshots: false);
        var target = window.Playlists.Single(p => p.Id == first.Id);
        var browsed = window.Playlists.Single(p => p.Id == second.Id);
        window.SelectedPlaylist = target;
        window.FileGrid.SelectedItem = target.Tracks[1];
        window.FileGrid.SelectedItems.Add(target.Tracks[2]);
        window.SelectTrackInPlaylist(target, target.Tracks[0]);
        await window.LyricsLoading;
        Check(window.SelectedTrack == target.Tracks[0] && window.FileGrid.SelectedItem == target.Tracks[0] &&
            window.FileGrid.SelectedItems.Count == 1, "Same-playlist navigation clears multiselection and selects the target file");
        Check(window.HasLyrics && window.InfoTitle == Path.GetFileName(path) &&
            window.CurrentLyrics.Lines[0].Text == "Navigation lyric one", "Track navigation refreshes information and embedded lyrics");
        window.SelectedPlaylist = browsed;
        window.FileGrid.SelectedItem = browsed.Tracks[0];
        await window.LyricsLoading;
        Check(!window.HasLyrics, "Browsing a different playlist shows its selected-file information");
        window.SelectTrackInPlaylist(target, target.Tracks[0]);
        await window.LyricsLoading;
        await Task.Delay(100);
        Check(window.SelectedPlaylist == target && window.SelectedTrack == target.Tracks[0] &&
            window.FileGrid.SelectedItem == target.Tracks[0] && window.FileGrid.SelectedItems.Count == 1,
            "Cross-playlist navigation selects the target playlist and file");
        Check(window.HasLyrics && window.CoverArt is null && window.InfoTitle == Path.GetFileName(path),
            "Cross-playlist navigation restores target metadata and lyrics without stale artwork");
        Check(window.FileGrid.ItemContainerGenerator.ContainerFromItem(target.Tracks[0]) is DataGridRow { IsVisible: true },
            "Navigation scrolls the target row into view");
        Check(window.NowPlaying == "No track playing", "Selection navigation does not open or start an audio file");
        window.Close();
        Console.WriteLine("Themed waveform-ring About dialog and selection/metadata/lyrics navigation passed without audio output.");
    }

    private static async Task TestAboutAsync(MainWindow window, bool captureScreenshots = true)
    {
        foreach (AppTheme theme in new[] { AppTheme.Light, AppTheme.Dark }) {
            Appearance.Apply(theme, AccentScheme.Purple);
            var completion = new TaskCompletionSource();
            _ = window.Dispatcher.BeginInvoke(async () => {
                try {
                    var dialog = Application.Current.Windows.OfType<AboutDialog>().Single();
                    await Task.Delay(80);
                    Check(dialog.Owner == window && dialog.Icon == window.Icon && !dialog.ShowInTaskbar,
                        "About uses the app icon and is owned by the main window");
                    Check(Descendants<TextBlock>(dialog).Any(t => t.Text == "WPlayer 1.0.0") &&
                        typeof(AboutDialog).Assembly.GetName().Version == new Version(1, 0, 0, 0),
                        "About displays WPlayer 1.0.0 from the application's assembly version");
                    var image = Descendants<Image>(dialog).Single();
                    Check(dialog.IsLoaded && image.IsVisible && image.ActualWidth == 64,
                        "About dialog and waveform-ring image finish layout before interaction");
                    Check(image.Source is BitmapSource { PixelWidth: 64, PixelHeight: 64 },
                        "About displays the four-color waveform-ring icon at its native size");
                    Check(((SolidColorBrush)dialog.Background).Color ==
                        ((SolidColorBrush)Application.Current.Resources["WindowBackground"]).Color,
                        "About follows the selected light/dark palette");
                    Check(Descendants<TextBlock>(dialog).Any(t => t.Text.StartsWith("Library: ", StringComparison.Ordinal) &&
                        Directory.Exists(t.Text["Library: ".Length..])), "About preserves library information");
                    if (captureScreenshots) {
                        var capture = Capture(dialog, theme == AppTheme.Dark ? "about-dark.png" : "about-light.png");
                        Point iconPosition = image.TranslatePoint(new Point(), dialog);
                        byte[] pixels = new byte[64 * 64 * 4];
                        capture.CopyPixels(new Int32Rect((int)iconPosition.X, (int)iconPosition.Y, 64, 64), pixels, 64 * 4, 0);
                        Check(Enumerable.Range(0, 64 * 64).Count(i =>
                            Math.Max(pixels[i * 4], Math.Max(pixels[i * 4 + 1], pixels[i * 4 + 2])) -
                            Math.Min(pixels[i * 4], Math.Min(pixels[i * 4 + 1], pixels[i * 4 + 2])) > 100) > 100,
                            "About screenshot contains the rendered four-color ring, not an empty image");
                    }
                    Click(Descendants<Button>(dialog).Single(b => Equals(b.Content, "OK")));
                    completion.SetResult();
                }
                catch (Exception ex) {
                    completion.SetException(ex);
                    Application.Current.Windows.OfType<AboutDialog>().FirstOrDefault()?.Close();
                }
            });
            var help = Descendants<Menu>(window).First().Items.OfType<MenuItem>().Single(m => Equals(m.Header, "_Help"));
            help.Items.OfType<MenuItem>().Single(m => Equals(m.Header, "_About WPlayer"))
                .RaiseEvent(new RoutedEventArgs(MenuItem.ClickEvent));
            await completion.Task;
            Check(!Application.Current.Windows.OfType<AboutDialog>().Any(), "About OK button closes the modal dialog");
        }
        Appearance.Apply(window.Settings.Theme, window.Settings.Accent);
    }

    private static async Task TestUiAsync()
    {
        var store = new LibraryStore(Path.Combine(root, "UI library"));
        var window = new MainWindow(store);
        window.Show();
        window.VolumeSlider.Value = 0;
        await Task.Delay(150);
        Check(window.Playlists.Count == 0, "UI empty library state");
        Check(!window.NowPlayingButton.IsEnabled, "Now-playing navigation is disabled without an open track");
        Click(window.NowPlayingButton);
        Check(window.SelectedPlaylist is null && window.SelectedTrack is null, "Now-playing navigation safely ignores an empty library");
        await TestAboutAsync(window);
        var modalCompletion = new TaskCompletionSource();
        _ = window.Dispatcher.BeginInvoke(async () => {
            try {
                var dialog = Application.Current.Windows.OfType<PlaylistDialog>().Single();
                dialog.NameBox.Text = "Stereo listening";
                await dialog.AddAsync([stereo, mp3]);
                Check(dialog.Tracks.Count == 2, "Playlist dialog imports audio");
                Click(dialog.SaveButton);
                modalCompletion.SetResult();
            }
            catch (Exception ex) {
                modalCompletion.SetException(ex);
                Application.Current.Windows.OfType<PlaylistDialog>().FirstOrDefault()?.Close();
            }
        });
        Click(Descendants<Button>(window).Single(b => AutomationProperties.GetName(b) == "New playlist"));
        await modalCompletion.Task;
        Check(window.Playlists.Count == 1 && window.SelectedPlaylist?.Name == "Stereo listening", "New playlist UI");
        Check(store.LoadPlaylists().Single().Tracks.Count == 2, "Playlist creation persisted");
        await window.AddPathsAsync([raw, wma]);
        Check(window.SelectedPlaylist?.Tracks.Count == 4, "Main file panel add");
        Check(store.LoadPlaylists().Single().Tracks.Count == 4, "File additions persisted");
        await TestOriginalFileHandoffUiAsync(window, store);
        window.FileGrid.SelectedItem = window.SelectedPlaylist!.Tracks[0];
        await Task.Delay(80);
        Check(window.InfoFormat.Contains("Stereo (2 channels)"), "Stereo information displayed");
        Click(window.PlayButton);
        await WaitAsync(() => window.PlaybackState == "Playing", 10000);
        Check(window.NowPlaying.Contains(Path.GetFileName(stereo)), "UI now playing");
        Click(window.PlayButton);
        Check(window.PlaybackState is "Paused" or "Stopped", "UI play/pause toggle");
        var volume = window.VolumeSlider;
        volume.Value = 0.4;
        Slider.IncreaseSmall.Execute(null, volume);
        Near(volume.Value, 0.45, 0.001, "Themed volume slider preserves keyboard commands");
        window.UpdateLayout();
        var volumeTrack = (System.Windows.Controls.Primitives.Track)volume.Template.FindName("PART_Track", volume);
        Drag(volumeTrack.Thumb, 5, 0);
        Check(volume.Value > 0.45, "Themed volume thumb still drags to change volume");
        volume.Value = 0.23;
        Check(window.Settings.Volume == 0.23, "UI volume binding");
        window.ModeBox.SelectedValue = PlaybackMode.ListLoop;
        Check(window.Settings.Mode == PlaybackMode.ListLoop, "UI playback mode binding");
        await Task.Delay(700);
        Check(store.LoadSettings().Volume == 0.23 && store.LoadSettings().Mode == PlaybackMode.ListLoop, "Debounced settings persistence");
        modalCompletion = new TaskCompletionSource();
        _ = window.Dispatcher.BeginInvoke(() => {
            try {
                var dialog = Application.Current.Windows.OfType<SettingsDialog>().Single();
                dialog.RateBox.Text = "44100";
                dialog.ChannelBox.SelectedIndex = 1;
                dialog.BitsBox.SelectedItem = 16;
                Click(Descendants<Button>(dialog).Single(b => Equals(b.Content, "Save")));
                modalCompletion.SetResult();
            }
            catch (Exception ex) {
                modalCompletion.SetException(ex);
                Application.Current.Windows.OfType<SettingsDialog>().FirstOrDefault()?.Close();
            }
        });
        Click(Descendants<Button>(window).Single(b => Equals(b.Content, window.RawStatus)));
        await modalCompletion.Task;
        Check(window.Settings.RawChannels == 2 && window.RawStatus.Contains("44100 Hz | Stereo"), "Raw stereo settings UI/status");
        var playlist = window.SelectedPlaylist;
        var options = Descendants<Button>(window).Single(b => AutomationProperties.GetName(b) == "Playlist options");
        Click(options);
        var rename = (MenuItem)options.ContextMenu.Items[0];
        modalCompletion = new TaskCompletionSource();
        _ = window.Dispatcher.BeginInvoke(() => {
            try {
                var dialog = Application.Current.Windows.OfType<NameDialog>().Single();
                Descendants<TextBox>(dialog).Single().Text = "Renamed listening";
                Click(Descendants<Button>(dialog).Single(b => Equals(b.Content, "Rename")));
                modalCompletion.SetResult();
            }
            catch (Exception ex) {
                modalCompletion.SetException(ex);
                Application.Current.Windows.OfType<NameDialog>().FirstOrDefault()?.Close();
            }
        });
        rename.RaiseEvent(new RoutedEventArgs(MenuItem.ClickEvent));
        await modalCompletion.Task;
        options.ContextMenu.IsOpen = false;
        Check(playlist!.Name == "Renamed listening" && store.LoadPlaylists().Single().Name == playlist.Name, "Rename menu UI and persistence");
        window.FileGrid.SelectedItem = playlist.Tracks[1];
        var remove = Descendants<Button>(window.FileGrid).First(b => AutomationProperties.GetName(b) == "Remove file" &&
            b.Tag == playlist.Tracks[1]);
        Click(remove);
        Check(playlist.Tracks.Count == 3 && File.Exists(mp3), "Row recycle button only removes playlist entry");
        Check(store.LoadPlaylists().Single().Tracks.Count == 3, "Removal persisted");
        window.FileGrid.SelectedItem = playlist.Tracks[0];
        string screenshot = Path.GetFullPath(Path.Combine(AppContext.BaseDirectory, @"..\..\..\..\..\artifacts\smoke-test.png"));
        Directory.CreateDirectory(Path.GetDirectoryName(screenshot)!);
        window.UpdateLayout();
        var image = new RenderTargetBitmap((int)window.ActualWidth, (int)window.ActualHeight, 96, 96, PixelFormats.Pbgra32);
        image.Render(window);
        var encoder = new PngBitmapEncoder();
        encoder.Frames.Add(BitmapFrame.Create(image));
        using (var stream = File.Create(screenshot)) encoder.Save(stream);
        Console.WriteLine("UI screenshot: " + screenshot);
        var other = new Playlist { Name = "Other list", Tracks = [new Track { FilePath = stereo }] };
        other.Renumber();
        store.Save(other);
        window.Playlists.Add(other);
        window.SelectedPlaylist = other;
        var menu = Descendants<Menu>(window).First();
        var playbackMenu = menu.Items.Cast<MenuItem>().Single(m => Equals(m.Header, "_Playback"));
        playbackMenu.Items.OfType<MenuItem>().Single(m => Equals(m.Header, "_Next track"))
            .RaiseEvent(new RoutedEventArgs(MenuItem.ClickEvent));
        await WaitAsync(() => window.PlaybackState == "Playing", 10000);
        Check(window.NowPlaying.Contains(playlist.Name) && window.NowPlaying.Contains(Path.GetFileName(raw)), "Browsing another playlist preserves the active playback queue");
        Click(Descendants<Button>(window).Single(b => AutomationProperties.GetName(b) == "Stop"));
        await Task.Delay(80);
        var otherOptions = Descendants<Button>(window).Single(b =>
            AutomationProperties.GetName(b) == "Playlist options" && b.Tag == other);
        Click(otherOptions);
        var delete = (MenuItem)otherOptions.ContextMenu.Items[1];
        modalCompletion = new TaskCompletionSource();
        _ = window.Dispatcher.BeginInvoke(() => {
            try {
                IntPtr popup = FindDialog("Delete playlist");
                Check(popup != IntPtr.Zero, "Playlist deletion confirmation is shown");
                SendMessage(popup, 0x0111, new IntPtr(6), IntPtr.Zero);
                modalCompletion.SetResult();
            }
            catch (Exception ex) {
                modalCompletion.SetException(ex);
            }
        });
        delete.RaiseEvent(new RoutedEventArgs(MenuItem.ClickEvent));
        await modalCompletion.Task;
        otherOptions.ContextMenu.IsOpen = false;
        Check(window.Playlists.Count == 1 && store.LoadPlaylists().Count == 1 && File.Exists(stereo), "Delete playlist menu preserves original audio files");
        window.Close();
        var reopened = new MainWindow(new LibraryStore(store.Root));
        reopened.Show();
        await Task.Delay(80);
        Check(reopened.SelectedPlaylist?.Name == "Renamed listening" && reopened.SelectedPlaylist.Tracks.Count == 3, "UI restart restores selected playlist and files");
        Check(reopened.Settings.RawChannels == 2, "UI restart restores stereo raw format");
        Check(reopened.VolumeText.Text == "23%", "UI restart volume readout");
        reopened.Close();
        Console.WriteLine("Actual WPF controls, dialogs, playlist/file mutations, settings, and restart passed.");
    }

    private static async Task TestOriginalFileHandoffUiAsync(MainWindow window, LibraryStore store)
    {
        string capturePath = Path.Combine(root, "handoff-capture.json");
        string? oldCapturePath = Environment.GetEnvironmentVariable("WPLAYER_TEST_HANDOFF_CAPTURE");
        string oldExecutable = window.Settings.WinsapPath;
        string[] before = Directory.GetFiles(root).Order(StringComparer.Ordinal).ToArray();
        window.Settings.WinsapPath = Environment.ProcessPath!;
        Environment.SetEnvironmentVariable("WPLAYER_TEST_HANDOFF_CAPTURE", capturePath);
        try {
            foreach (Track track in window.SelectedPlaylist!.Tracks) {
                byte[] original = File.ReadAllBytes(track.FilePath);
                window.FileGrid.SelectedItem = track;
                window.FileGrid.ContextMenu.Items.OfType<MenuItem>().Single(m => Equals(m.Header, "Open in _WinSap"))
                    .RaiseEvent(new RoutedEventArgs(MenuItem.ClickEvent));
                await WaitAsync(() => File.Exists(capturePath), 10000);
                var capture = JsonSerializer.Deserialize<HandoffCapture>(File.ReadAllText(capturePath))!;
                Check(capture.Arguments.Length == 1 && capture.Arguments[0] == track.FileName,
                    $"{track.Format} context menu passes the original filename as a single process argument");
                Check(Path.Combine(capture.WorkingDirectory, capture.Arguments[0]) == track.FilePath,
                    $"{track.Format} launched process receives the original file location");
                Check(File.ReadAllBytes(track.FilePath).SequenceEqual(original),
                    $"{track.Format} context menu leaves original audio bytes unchanged");
                Check(window.Status == $"Sent original file to WinSap: {track.FileName}", "UI reports original-file handoff");
                File.Delete(capturePath);
            }
            Check(!Directory.Exists(Path.Combine(store.Root, "analysis")), "UI handoff creates no analysis copies");
            Check(Directory.GetFiles(root).Order(StringComparer.Ordinal).SequenceEqual(before),
                "UI handoff creates no alternate audio files");
        }
        finally {
            window.Settings.WinsapPath = oldExecutable;
            Environment.SetEnvironmentVariable("WPLAYER_TEST_HANDOFF_CAPTURE", oldCapturePath);
            File.Delete(capturePath);
        }
    }

    private sealed record HandoffCapture(string[] Arguments, string WorkingDirectory);

    private static async Task TestWinsapHandoffAsync()
    {
        string? executable = WinsapLauncher.FindExecutable("");
        if (executable is null) {
            Console.WriteLine("WinSap binary not found; original-file process arguments were verified, launch integration skipped.");
            return;
        }
        string originalPath = Path.Combine(root, "original-mono.wav");
        byte[] samples = Samples(44100, 1, 1);
        using (var wave = File.Create(originalPath)) {
            PcmWave.WriteHeader(wave, samples.Length, 44100, 1, 16);
            wave.Write(samples);
        }
        byte[] original = File.ReadAllBytes(originalPath);
        using var process = Process.Start(WinsapLauncher.CreateStartInfo(executable, originalPath))!;
        try {
            Check(await Task.Run(() => process.WaitForInputIdle(10000)), "WinSap reached input-idle after original WAV handoff");
            await Task.Delay(400);
            process.Refresh();
            Check(!process.HasExited && process.MainWindowHandle != IntPtr.Zero, "WinSap opened an actual main window");
            Check(FindDialog(null, process.Id) == IntPtr.Zero, "WinSap did not display a file-open error dialog");
            Check(File.ReadAllBytes(originalPath).SequenceEqual(original), "Actual WinSap launch leaves the original file unchanged");
            Check(!Directory.Exists(Path.Combine(root, "analysis")), "Actual WinSap launch creates no analysis copies");
            Console.WriteLine("Actual WinSap launch of original WAV from Unicode/space-containing directory passed.");
        }
        finally {
            if (!process.HasExited) {
                process.CloseMainWindow();
                if (!await Task.Run(() => process.WaitForExit(5000))) process.Kill();
            }
        }
    }

    private static IntPtr FindDialog(string? title, int? processId = null)
    {
        IntPtr result = IntPtr.Zero;
        EnumWindows((window, _) => {
            GetWindowThreadProcessId(window, out uint owner);
            if (owner != (processId ?? Environment.ProcessId)) return true;
            var className = new StringBuilder(128);
            GetClassName(window, className, className.Capacity);
            if (className.ToString() != "#32770") return true;
            var name = new StringBuilder(256);
            GetWindowText(window, name, name.Capacity);
            if (title is null || name.ToString() == title) {
                result = window;
                return false;
            }
            return true;
        }, IntPtr.Zero);
        return result;
    }

    private delegate bool WindowCallback(IntPtr window, IntPtr data);
    [DllImport("user32.dll")]
    private static extern bool EnumWindows(WindowCallback callback, IntPtr data);
    [DllImport("user32.dll")]
    private static extern uint GetWindowThreadProcessId(IntPtr window, out uint processId);
    [DllImport("user32.dll", CharSet = CharSet.Unicode)]
    private static extern int GetClassName(IntPtr window, StringBuilder text, int count);
    [DllImport("user32.dll", CharSet = CharSet.Unicode)]
    private static extern int GetWindowText(IntPtr window, StringBuilder text, int count);
    [DllImport("user32.dll")]
    private static extern IntPtr SendMessage(IntPtr window, uint message, IntPtr wParam, IntPtr lParam);
    [DllImport("kernel32.dll", SetLastError = true)]
    [return: MarshalAs(UnmanagedType.Bool)]
    private static extern bool DeviceIoControl(Microsoft.Win32.SafeHandles.SafeFileHandle file, uint code,
        IntPtr input, uint inputLength, IntPtr output, uint outputLength, out uint returned, IntPtr overlapped);

    private static async Task WaitAsync(Func<bool> predicate, int timeoutMs)
    {
        var timer = Stopwatch.StartNew();
        while (!predicate()) {
            if (timer.ElapsedMilliseconds > timeoutMs) throw new TimeoutException("Timed out waiting for media/UI operation.");
            await Task.Delay(25);
        }
    }

    private static void Click(Button button) => button.RaiseEvent(new RoutedEventArgs(Button.ClickEvent));

    private static IEnumerable<T> Descendants<T>(DependencyObject root) where T : DependencyObject
    {
        for (int i = 0; i < VisualTreeHelper.GetChildrenCount(root); i++) {
            DependencyObject child = VisualTreeHelper.GetChild(root, i);
            if (child is T result) yield return result;
            foreach (T nested in Descendants<T>(child)) yield return nested;
        }
    }

    private static byte[] Samples(int rate, int channels, int seconds)
    {
        using var stream = new MemoryStream();
        using var writer = new BinaryWriter(stream, Encoding.ASCII, true);
        for (int i = 0; i < rate * seconds; i++) {
            for (int channel = 0; channel < channels; channel++) {
                writer.Write((short)(Math.Sin(2 * Math.PI * (channel == 0 ? 440 : 660) * i / rate) * 5000));
            }
        }
        return stream.ToArray();
    }

    private sealed class BindingTrace : TraceListener
    {
        public override void Write(string? message) { }
        public override void WriteLine(string? message)
        {
            if (message?.Contains("Error:", StringComparison.Ordinal) == true) bindingErrors.Add(message);
        }
    }
}
