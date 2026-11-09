using System.IO;
using System.Windows;
using System.Windows.Automation;
using System.Windows.Controls;
using WPlayer;
using Track = WPlayer.Track;

internal static partial class Program
{
    private static async Task TestPlaylistMemoryAsync()
    {
        var limits = new PlayerSettings();
        Guid newest = Guid.Empty;
        for (int i = 0; i <= PlayerSettings.MaxPlaylistMemory + 5; i++) limits.Remember(newest = Guid.NewGuid(), Guid.NewGuid(), i);
        Check(limits.PlaylistMemory.Count == PlayerSettings.MaxPlaylistMemory && limits.PlaylistMemory[0].Playlist == newest,
            "Playlist memory keeps the 200 most recently used playlists");

        var store = new LibraryStore(Path.Combine(root, "Playlist memory library"));
        var first = new Playlist { Name = "First memory", Tracks = [
            new Track { FilePath = stereo }, new Track { FilePath = mp3 }, new Track { FilePath = wma }
        ] };
        var second = new Playlist { Name = "Second memory", Tracks = [new Track { FilePath = raw }, new Track { FilePath = stereo }] };
        first.Renumber();
        second.Renumber();
        store.Save(first);
        store.Save(second);
        var settings = store.LoadSettings();
        settings.Mode = PlaybackMode.SingleFile;
        settings.Volume = 0;
        store.SaveSettings(settings);

        var window = new MainWindow(store);
        window.Show();
        await Task.Delay(100);
        var a = window.Playlists.Single(p => p.Id == first.Id);
        var b = window.Playlists.Single(p => p.Id == second.Id);
        window.SelectedPlaylist = a;
        window.SelectedTrack = a.Tracks[2];
        window.SelectedPlaylist = b;
        Check(window.SelectedTrack == b.Tracks[0], "A playlist without memory starts at its first file");
        window.SelectedTrack = b.Tracks[1];
        window.SelectedPlaylist = a;
        await Task.Delay(100);
        Check(window.SelectedTrack == a.Tracks[2] && window.FileGrid.SelectedItem == a.Tracks[2],
            "Switching back to a playlist restores its selected file instead of the first file");
        window.SelectedPlaylist = b;
        Check(window.SelectedTrack == b.Tracks[1], "Each playlist keeps its own selected file");

        void PlaySelected() => ((MenuItem)window.FileGrid.ContextMenu.Items[0]).RaiseEvent(new RoutedEventArgs(MenuItem.ClickEvent));
        window.SelectedPlaylist = a;
        window.SelectedTrack = a.Tracks[1];
        PlaySelected();
        await WaitAsync(() => window.PlaybackState == "Playing", 10000);
        Click(window.PlayButton);
        window.PositionSlider.Value = 1.2;
        await Task.Delay(150);
        window.SelectedPlaylist = b;
        PlaySelected();
        await WaitAsync(() => window.PlaybackState == "Playing" && window.NowPlaying.StartsWith(b.Name), 10000);
        Click(window.PlayButton);
        window.SelectedPlaylist = a;
        Check(window.SelectedTrack == a.Tracks[1], "The interrupted file is selected after returning to its playlist");
        PlaySelected();
        await WaitAsync(() => window.PlaybackState == "Playing" && window.NowPlaying.StartsWith(a.Name), 10000);
        Click(window.PlayButton);
        Check(window.PositionSlider.Value >= 1.15, $"Playing the remembered file resumes at its saved position ({window.PositionSlider.Value:0.00})");
        window.PositionSlider.Value = 0.8;
        await Task.Delay(150);
        window.SelectedPlaylist = b;
        window.Close();

        settings = store.LoadSettings();
        Check(settings.Recall(a.Id) is { } saved && saved.Track == a.Tracks[1].Id && Math.Abs(saved.Position - 0.8) < 0.1 &&
            settings.Recall(b.Id)?.Track == b.Tracks[1].Id, "Every playlist's file and position are saved on exit");
        var reopened = new MainWindow(new LibraryStore(store.Root));
        reopened.Show();
        await Task.Delay(100);
        reopened.SelectedPlaylist = reopened.Playlists.Single(p => p.Id == b.Id);
        Check(reopened.SelectedTrack?.Id == b.Tracks[1].Id, "Restart restores a non-playing playlist's selected file");
        reopened.SelectedPlaylist = reopened.Playlists.Single(p => p.Id == a.Id);
        Check(reopened.SelectedTrack?.Id == a.Tracks[1].Id && reopened.PlaybackState == "Stopped",
            "Restart restores the played playlist's file without autoplay");
        Click(reopened.PlayButton);
        await WaitAsync(() => reopened.PlaybackState == "Playing", 10000);
        Click(reopened.PlayButton);
        Check(reopened.PositionSlider.Value >= 0.75, "Play after restart resumes from the saved position");
        Click(Descendants<Button>(reopened).First(b => AutomationProperties.GetName(b) == "Stop"));
        await Task.Delay(150);
        reopened.Close();
        Check(store.LoadSettings().Recall(a.Id)?.Position == 0, "Stopping playback resets the remembered position");
        Console.WriteLine("Per-playlist selected file and playback position memory passed.");
    }
}
