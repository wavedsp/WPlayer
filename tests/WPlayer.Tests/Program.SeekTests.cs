using System.Runtime.InteropServices;
using System.IO;
using System.Windows;
using WPlayer;

internal static partial class Program
{
    private static async Task TestSeekWindowAsync(bool noInput)
    {
        File.WriteAllText(Path.ChangeExtension(stereo, ".lrc"),
            string.Join("\n", Enumerable.Range(0, 50).Select(i =>
                $"[00:{i * 40 / 1000:00}.{i * 40 % 1000:000}]Playback folding lyric {i}")));
        var store = new LibraryStore(Path.Combine(root, "seek library"));
        var playlist = new Playlist { Name = "Seek regression", Tracks = [
            new Track { FilePath = stereo, DurationSeconds = 2, SampleRate = 44100, Channels = 2, BitsPerSample = 16 }
        ] };
        playlist.Renumber();
        store.Save(playlist);
        var window = new MainWindow(store);
        window.Show();
        window.VolumeSlider.Value = 0;
        try {
            await window.LyricsLoading;
            Check(window.LyricsPanel.IsVisible, "Available lyrics are visible before folding during playback");
            Click(window.PlayButton);
            await WaitAsync(() => window.PlaybackState == "Playing" && window.PositionSlider.Value > 0.05, 10000);
            Click(window.PlayButton);
            await WaitAsync(() => window.PlaybackState == "Paused", 5000);
            string playing = window.NowPlaying;
            Click(window.InfoButton);
            window.UpdateLayout();
            Check(!window.InfoDetails.IsVisible && window.NowPlaying == playing && window.PlaybackState == "Paused",
                "Folding preserves the playing filename and paused playback");
            window.PositionSlider.Value = window.PositionSlider.Maximum * 0.4;
            await Task.Delay(150);
            Near(window.PositionSlider.Value, window.PositionSlider.Maximum * 0.4, 0.08,
                "Playback-position control still seeks while information is folded");
            await WaitAsync(() => window.CurrentLyrics.Lines.Any(line => line.IsCurrent &&
                line.Seconds >= 0.7 && line.Seconds <= 0.85), 5000);
            Click(window.InfoButton);
            window.UpdateLayout();
            Check(window.NowPlaying == playing && window.PlaybackState == "Paused" && window.LyricsPanel.IsVisible,
                "Expansion restores synchronized lyrics without restarting playback");
            if (noInput) {
                Console.WriteLine("SKIP (--no-input): physical mouse seek checks require an interactive desktop accepting injected input.");
                window.PositionSlider.Value = window.PositionSlider.Maximum * 0.65;
                await Task.Delay(150);
                Near(window.PositionSlider.Value, window.PositionSlider.Maximum * 0.65, 0.08,
                    "Changing the UI position seeks the paused audio");
            }
            else await TestPositionGestureAsync(window);
        }
        finally { window.Close(); }
    }

    private static async Task TestPositionGestureAsync(MainWindow window)
    {
        window.Activate();
        var slider = window.PositionSlider;
        var track = (System.Windows.Controls.Primitives.Track)slider.Template.FindName("PART_Track", slider);
        async Task Move(double fraction)
        {
            var point = track.PointToScreen(new Point(track.Thumb.ActualWidth / 2 +
                (track.ActualWidth - track.Thumb.ActualWidth) * fraction, track.ActualHeight / 2));
            Check(SetSeekCursorPos((int)point.X, (int)point.Y), "Move the seek test pointer");
            await Task.Delay(50);
        }
        await Move(0.35);
        await SeekMouseButtonAsync(2);
        try {
            Near(slider.Value, slider.Maximum * 0.35, 0.05, "Audio track click selects the clicked position");
            Check(slider.IsMouseCaptured && slider.FocusVisualStyle is null &&
                slider.Template.FindName("FocusBorder", slider) is null, "Audio seeking has no rectangular focus box");
            await Move(0.65);
            Near(slider.Value, slider.Maximum * 0.65, 0.05, "Dragging updates the audio seek position");
        }
        finally { await SeekMouseButtonAsync(4); }
        Check(window.PlayButton.IsKeyboardFocused && !slider.IsMouseCaptured, "Audio seek release returns focus to Play");
        await Task.Delay(120);
        Near(slider.Value, slider.Maximum * 0.65, 0.08, "The actual paused audio remains at the completed drag position");
    }

    [DllImport("user32.dll", EntryPoint = "SetCursorPos")]
    private static extern bool SetSeekCursorPos(int x, int y);
    [StructLayout(LayoutKind.Explicit, Size = 40)]
    private struct SeekMouseInput
    {
        [FieldOffset(20)] public uint Flags;
    }
    [DllImport("user32.dll", EntryPoint = "SendInput")]
    private static extern uint SendSeekInput(uint count, SeekMouseInput[] input, int size);
    private static async Task SeekMouseButtonAsync(uint flags)
    {
        Check(SendSeekInput(1, [new SeekMouseInput { Flags = flags }], 40) == 1, "Send a real audio seek mouse gesture");
        await Task.Delay(50);
    }
}
