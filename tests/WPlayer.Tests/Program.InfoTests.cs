using System.IO;
using System.Text;
using System.Windows;
using System.Windows.Automation;
using System.Windows.Controls;
using WPlayer;

internal static partial class Program
{
    private static async Task TestInfoVisibilityAsync()
    {
        string media = Path.Combine(root, "foldable information.mp3");
        File.Copy(CreateArtworkFixture(), media);
        File.WriteAllText(Path.ChangeExtension(media, ".lrc"),
            string.Join("\n", Enumerable.Range(0, 60).Select(i => $"[00:{i:00}.00]Foldable lyric {i}")),
            new UTF8Encoding(false));
        var store = new LibraryStore(Path.Combine(root, "Foldable information library"));
        var playlist = new Playlist { Name = "Folding", Tracks = [
            new Track { FilePath = media, Title = "Foldable information", Artist = "Artist", Album = "Album" },
            new Track { FilePath = raw }
        ] };
        playlist.Renumber();
        store.Save(playlist);
        var window = new MainWindow(store) { Height = 900 };
        window.Show();
        try {
            await Task.WhenAll(window.ArtworkLoading, window.LyricsLoading);
            window.UpdateLayout();
            Check(window.Settings.InfoExpanded && window.Settings.ShowLyrics && window.ShowLyricsMenu.IsChecked,
                "Information and lyrics are enabled by default");
            Check(window.InfoDetails.IsVisible && window.InfoLines.IsVisible && window.LyricsPanel.IsVisible,
                "Four information lines and available lyrics are initially displayed");
            Check(window.CoverFrame.IsVisible && window.CoverArt is not null, "Expanded details include embedded artwork");
            Check((string)window.InfoButton.Content == "\uE70D" &&
                AutomationProperties.GetName(window.InfoButton) == "Hide file information",
                "Expanded information has a downward-facing collapse chevron and accessible label");
            Drag(window.InfoDivider, 0, -25);
            window.UpdateLayout();
            double fraction = window.FilePanelRow.Height.Value /
                (window.FilePanelRow.Height.Value + window.InfoPanelRow.Height.Value);
            double expandedFileHeight = window.FilePanelRow.ActualHeight;
            double expandedInfoHeight = window.InfoPanelRow.ActualHeight;
            string playbackState = window.PlaybackState;
            Track selected = window.SelectedTrack!;
            Click(window.InfoButton);
            window.UpdateLayout();
            Check(!window.Settings.InfoExpanded && window.Settings.ShowLyrics, "Collapsing does not change the independent lyrics preference");
            Check(!window.InfoDetails.IsVisible && !window.InfoLines.IsVisible && !window.CoverFrame.IsVisible &&
                !window.LyricsPanel.IsVisible, "Collapsed information hides metadata, artwork and lyrics");
            Check(window.PlaybackControls.IsVisible && window.NowPlayingButton.IsVisible && window.InfoButton.IsVisible,
                "Filename, playback controls and expand button remain visible");
            Check(!window.InfoDivider.IsVisible && window.InfoDividerRow.ActualHeight == 0 &&
                window.InfoPanelRow.Height.IsAuto, "Collapsed information does not reserve divider or detail space");
            Near(window.InfoPanel.ActualHeight, window.PlaybackControls.ActualHeight + 2, 1,
                "Collapsed panel is only as tall as its playback controls and border");
            Check(window.FilePanelRow.ActualHeight > expandedFileHeight + 100,
                "File list receives the freed information area");
            Check((string)window.InfoButton.Content == "\uE70E" &&
                AutomationProperties.GetItemStatus(window.InfoButton) == "Collapsed", "Collapsed panel has an upward-facing expand chevron");
            Check(window.SelectedTrack == selected && window.PlaybackState == playbackState,
                "Folding does not change selection or playback");
            Capture(window, "info-collapsed.png");
            Click(window.InfoButton);
            window.UpdateLayout();
            Near(window.InfoPanelRow.ActualHeight, expandedInfoHeight, 1, "Expanding restores the user's resized information panel");
            Check(window.LyricsPanel.IsVisible && window.InfoLines.IsVisible, "Expanding restores lyrics and information");

            void ToggleLyrics()
            {
                window.ShowLyricsMenu.IsChecked = !window.ShowLyricsMenu.IsChecked;
                window.ShowLyricsMenu.RaiseEvent(new RoutedEventArgs(MenuItem.ClickEvent));
                window.UpdateLayout();
            }
            ToggleLyrics();
            Check(!window.Settings.ShowLyrics && window.HasLyrics && !window.LyricsPanel.IsVisible &&
                window.InfoLines.IsVisible && window.CoverFrame.IsVisible, "Lyrics can be hidden without hiding metadata or artwork");
            Check(window.InfoPanelRow.MinHeight == 270, "Hidden lyrics do not impose the tall narrow-layout minimum");
            window.Width = 1800;
            await Task.Delay(80);
            window.UpdateLayout();
            Check(Grid.GetColumnSpan(window.MetadataPanel) == 2, "Hidden lyrics do not reserve an empty wide-layout column");
            Capture(window, "info-without-lyrics.png");
            ToggleLyrics();
            Check(window.LyricsPanel.IsVisible && Grid.GetColumn(window.LyricsPanel) == 1 &&
                Grid.GetColumnSpan(window.MetadataPanel) == 1, "Re-enabled lyrics return beside metadata in wide layout");
            window.Width = window.MinWidth;
            await Task.Delay(80);
            window.UpdateLayout();
            Check(Grid.GetRow(window.LyricsPanel) == 1 && window.InfoPanelRow.MinHeight == 400,
                "Visible lyrics return below metadata with room at narrow width");
            Check(window.LyricsList.TranslatePoint(new Point(0, window.LyricsList.ActualHeight), window).Y <=
                window.PlaybackControls.TranslatePoint(new Point(), window).Y + 1,
                "Lyrics fit above playback controls when expanded");
            CheckTransportBounds(window);

            ToggleLyrics();
            window.SelectedTrack = window.SelectedPlaylist!.Tracks[1];
            await window.LyricsLoading;
            window.SelectedTrack = window.SelectedPlaylist.Tracks[0];
            Task pending = window.LyricsLoading;
            Click(window.InfoButton);
            await pending;
            window.UpdateLayout();
            Check(window.HasLyrics && !window.LyricsPanel.IsVisible && !window.InfoLines.IsVisible,
                "A pending lyric load cannot reopen a collapsed panel or override hidden lyrics");
            ToggleLyrics();
            Check(window.Settings.ShowLyrics && !window.InfoDetails.IsVisible && !window.LyricsPanel.IsVisible,
                "Enabling lyrics while folded does not expand the information area");
            ToggleLyrics();
            CheckTransportBounds(window);
            await Task.Delay(750);
            Check(store.LoadSettings() is { InfoExpanded: false, ShowLyrics: false },
                "Both visibility preferences are saved without waiting for application exit");
            window.Close();
            Near(store.LoadSettings().Layout!.FilePanelFraction, fraction, 0.000001,
                "Closing while collapsed saves the expanded splitter ratio, not the Auto row");
        }
        finally { if (window.IsVisible) window.Close(); }

        var reopened = new MainWindow(new LibraryStore(store.Root));
        reopened.Show();
        try {
            await reopened.LyricsLoading;
            reopened.UpdateLayout();
            Check(!reopened.Settings.InfoExpanded && !reopened.Settings.ShowLyrics &&
                !reopened.InfoDetails.IsVisible && !reopened.ShowLyricsMenu.IsChecked,
                "Restart restores collapsed information and independently hidden lyrics");
            Near(reopened.InfoPanel.ActualHeight, reopened.PlaybackControls.ActualHeight + 2, 1,
                "A collapsed restart does not leave an empty information panel");
            Click(reopened.InfoButton);
            reopened.UpdateLayout();
            Check(reopened.InfoLines.IsVisible && !reopened.LyricsPanel.IsVisible,
                "Expansion after restart honors the hidden-lyrics preference");
            reopened.ShowLyricsMenu.IsChecked = true;
            reopened.ShowLyricsMenu.RaiseEvent(new RoutedEventArgs(MenuItem.ClickEvent));
            reopened.UpdateLayout();
            Check(reopened.LyricsPanel.IsVisible, "Lyrics can be restored after a collapsed restart");
            reopened.SelectedTrack = reopened.SelectedPlaylist!.Tracks[1];
            await reopened.LyricsLoading;
            reopened.UpdateLayout();
            Check(!reopened.HasLyrics && !reopened.LyricsPanel.IsVisible &&
                reopened.Settings.ShowLyrics && reopened.InfoPanelRow.MinHeight == 270,
                "Files without lyrics retain the preference without reserving empty space");
        }
        finally { reopened.Close(); }
        Check(store.LoadSettings() is { InfoExpanded: true, ShowLyrics: true },
            "Restored visible preferences persist");
        Console.WriteLine("Collapsible information, independent lyrics visibility, responsive layout and restart persistence passed.");
    }

    private static void CheckTransportBounds(MainWindow window)
    {
        foreach (FrameworkElement control in new FrameworkElement[] {
            window.NowPlayingButton, window.InfoButton, window.PositionSlider, window.PlayButton,
            window.VolumeSlider, window.ModeBox, window.TimeDisplay
        }) {
            Rect bounds = control.TransformToAncestor(window.InfoPanel).TransformBounds(new Rect(control.RenderSize));
            Check(control.IsVisible && bounds.Left >= 0 && bounds.Right <= window.InfoPanel.ActualWidth + 1 &&
                bounds.Top >= 0 && bounds.Bottom <= window.InfoPanel.ActualHeight + 1,
                $"Playback control remains visible and unclipped: {control.Name}");
        }
    }
}
