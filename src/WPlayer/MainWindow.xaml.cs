using System.Collections.ObjectModel;
using System.ComponentModel;
using System.Diagnostics;
using System.IO;
using System.Runtime.CompilerServices;
using System.Runtime.InteropServices;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Controls.Primitives;
using System.Windows.Input;
using System.Windows.Media;
using System.Windows.Threading;
using Microsoft.Win32;

namespace WPlayer;

public sealed record ModeChoice(PlaybackMode Mode, string Label, string Description);

public partial class MainWindow : Window, INotifyPropertyChanged
{
    private readonly LibraryStore store;
    private readonly PlaybackService playback = new();
    private readonly PlaybackOrder order = new();
    private readonly CancellationTokenSource lifetime = new();
    private readonly DispatcherTimer positionTimer;
    private readonly DispatcherTimer settingsTimer;
    private Playlist? selectedPlaylist;
    private Playlist? playingPlaylist;
    private Track? selectedTrack;
    private string status = "Ready";
    private bool ready;
    private bool seeking;
    private bool updatingPosition;
    private bool resuming;
    private double expandedFilePanelFraction = 0.6;
    private double unmutedVolume = 0.75;
    private CancellationTokenSource? artworkCancellation;
    private ImageSource? coverArt;
    public ImageSource? CoverArt { get => coverArt; private set { coverArt = value; Changed(); } }
    internal Task ArtworkLoading { get; private set; } = Task.CompletedTask;
    private CancellationTokenSource? lyricsCancellation;
    private int currentLyric = -1;
    public LyricsDocument CurrentLyrics { get; private set; } = new([]);
    public bool HasLyrics => CurrentLyrics.Lines.Count > 0;
    public bool AreLyricsVisible => HasLyrics && Settings.ShowLyrics;
    internal Task LyricsLoading { get; private set; } = Task.CompletedTask;

    public event PropertyChangedEventHandler? PropertyChanged;
    public ObservableCollection<Playlist> Playlists { get; }
    public PlayerSettings Settings { get; }
    public IReadOnlyList<ModeChoice> ModeChoices { get; } = [
        new(PlaybackMode.SingleFile, "One file only", "Play the current file once, then stop."),
        new(PlaybackMode.InOrder, "In order", "Play the playlist in sequence, stopping after its last file."),
        new(PlaybackMode.ListLoop, "List loop", "Play the playlist in sequence, then repeat it."),
        new(PlaybackMode.Shuffle, "Shuffle", "Play every file once per shuffled cycle, then reshuffle."),
        new(PlaybackMode.Random, "Random", "Make a fresh random choice each time; files can repeat before all have played."),
        new(PlaybackMode.RepeatOne, "One file loop", "Repeat the current file until stopped.")
    ];

    public Playlist? SelectedPlaylist {
        get => selectedPlaylist;
        set {
            selectedPlaylist = value;
            Changed();
            Changed(nameof(HasPlaylist));
            Changed(nameof(PlaylistHeading));
        }
    }
    public Track? SelectedTrack {
        get => selectedTrack;
        set {
            if (ReferenceEquals(selectedTrack, value)) return;
            selectedTrack = value;
            Changed();
            RefreshInfo();
            RememberSelection(value);
            ArtworkLoading = LoadArtworkAsync(value);
            LyricsLoading = LoadLyricsAsync(value);
        }
    }
    public string Status { get => status; private set { status = value; Changed(); } }
    public bool HasPlaylist => SelectedPlaylist is not null;
    public string PlaylistHeading => SelectedPlaylist?.Name ?? "Select or create a playlist";
    public string LibrarySummary => $"{Playlists.Count} playlists";
    public string RawStatus => $"Raw {Settings.RawSampleRate} Hz | {(Settings.RawChannels == 2 ? "Stereo" : "Mono")} | {Settings.RawBitsPerSample}-bit";
    public string NowPlaying => playback.Current is { } track
        ? $"{playingPlaylist?.Name}  /  {track.FileName}" : "No track playing";
    public bool CanShowPlayingTrack => playback.Current is not null && playingPlaylist is not null;
    public string PlaybackState => playback.IsOpening ? "Opening..." : playback.IsPlaying ? "Playing" :
        playback.Current is null ? "Stopped" : playback.Position > 0 ? "Paused" : "Stopped";
    public string InfoTitle => SelectedTrack is { } track
        ? string.IsNullOrWhiteSpace(track.Title) ? track.FileName : track.Title : "Select an audio file";
    public string InfoArtistAlbum => SelectedTrack is { } track
        ? string.Join("  /  ", new[] { track.Artist, track.Album }.Where(s => !string.IsNullOrWhiteSpace(s)))
        : "Add files to a playlist, then double-click a row to listen.";
    public string InfoFormat => SelectedTrack is { } track
        ? string.Join("   |   ", new[] {
            track.Format,
            track.SampleRate > 0 ? $"{track.SampleRate:N0} Hz" : "",
            track.Channels > 0 ? track.Channels == 2 ? "Stereo (2 channels)" : $"{track.Channels} channel" : "",
            track.BitsPerSample > 0 ? $"{track.BitsPerSample}-bit" : "",
            track.DurationText,
            $"{track.Size / 1024d / 1024d:0.##} MB"
        }.Where(s => s.Length > 0)) : "RAW / PCM, WAV, MP3 and WMA  |  Mono and stereo playback";

    public MainWindow(LibraryStore store)
    {
        this.store = store;
        Settings = store.LoadSettings();
        Appearance.Apply(Settings.Theme, Settings.Accent);
        Playlists = new ObservableCollection<Playlist>(store.LoadPlaylists(Settings.PlaylistOrder));
        foreach (Track track in Playlists.SelectMany(p => p.Tracks)) {
            if (!File.Exists(track.FilePath)) {
                track.Issue = "File not found. Remove it from the playlist or restore the original file.";
            }
            else if (track.IsRaw) {
                RefreshRaw(track);
            }
        }
        InitializeComponent();
        if (Settings.Layout is { } layout) {
            expandedFilePanelFraction = layout.FilePanelFraction;
            WindowStartupLocation = WindowStartupLocation.Manual;
            PlaylistColumn.Width = new GridLength(layout.PlaylistWidth);
            FilePanelRow.Height = new GridLength(layout.FilePanelFraction, GridUnitType.Star);
            InfoPanelRow.Height = new GridLength(1 - layout.FilePanelFraction, GridUnitType.Star);
            SourceInitialized += (_, _) => Safe(() => layout.Restore(this));
        }
        DataContext = this;
        playback.SetVolume(Settings.Volume);
        VolumeSlider.Value = Settings.Volume;
        VolumeText.Text = $"{Settings.Volume:P0}";
        MuteButton.Content = Settings.Volume == 0 ? "\uE74F" : "\uE767";
        playback.Changed += (_, _) => {
            RememberPlayingPosition();
            SaveSoon();
            UpdatePlayback();
        };
        playback.Warning += (_, message) => Status = message;
        playback.Ended += Playback_Ended;
        playback.Failed += (_, message) => {
            Status = "Playback failed";
            MessageBox.Show(this, message, "Playback error", MessageBoxButton.OK, MessageBoxImage.Error);
        };
        positionTimer = new DispatcherTimer(TimeSpan.FromMilliseconds(200), DispatcherPriority.Background,
            (_, _) => UpdatePosition(), Dispatcher);
        settingsTimer = new DispatcherTimer { Interval = TimeSpan.FromMilliseconds(600) };
        settingsTimer.Tick += (_, _) => {
            settingsTimer.Stop();
            Safe(() => store.SaveSettings(Settings));
        };
        ready = true;
        UpdateInfoVisibility();
        SelectedPlaylist = Playlists.FirstOrDefault(p => p.Id == Settings.LastPlayedPlaylist) ??
            Playlists.FirstOrDefault(p => p.Id == Settings.SelectedPlaylist) ?? Playlists.FirstOrDefault();
        SelectedTrack = RememberedTrack();
        UpdatePlayback();
        Loaded += async (_, _) => {
            if (SelectedTrack is { } remembered) FileGrid.ScrollIntoView(remembered);
            await playback.InitializeAsync();
            if (lifetime.IsCancellationRequested) return;
            if (playback.InitializationError is { } error) Status = "Audio initialization failed: " + error;
            if (store.Warnings.Count > 0) {
                MessageBox.Show(this, "Some library files could not be loaded. They have not been deleted.\n\n" +
                    string.Join("\n\n", store.Warnings), "WPlayer library warnings", MessageBoxButton.OK, MessageBoxImage.Warning);
            }
        };
    }

    private void Changed([CallerMemberName] string? name = null)
    {
        PropertyChanged?.Invoke(this, new PropertyChangedEventArgs(name));
    }

    private void RefreshInfo()
    {
        Changed(nameof(InfoTitle));
        Changed(nameof(InfoArtistAlbum));
        Changed(nameof(InfoFormat));
    }

    private async Task LoadArtworkAsync(Track? track)
    {
        artworkCancellation?.Cancel();
        artworkCancellation?.Dispose();
        var cancellation = CancellationTokenSource.CreateLinkedTokenSource(lifetime.Token);
        artworkCancellation = cancellation;
        CoverArt = null;
        if (track is null) return;
        try {
            ArtworkResult result = await Artwork.LoadAsync(track.FilePath, cancellation.Token);
            if (!cancellation.IsCancellationRequested && SelectedTrack == track) {
                CoverArt = result.Image;
                if (result.Warning is { } warning) Status = warning;
            }
        }
        catch (OperationCanceledException) when (cancellation.IsCancellationRequested) { }
    }

    private bool Safe(Action action)
    {
        try {
            action();
            return true;
        }
        catch (Exception ex) when (ex is IOException or UnauthorizedAccessException or COMException or
            System.ComponentModel.Win32Exception or InvalidOperationException or NotSupportedException) {
            Status = ex.Message;
            MessageBox.Show(this, ex.Message, "WPlayer", MessageBoxButton.OK, MessageBoxImage.Error);
            return false;
        }
    }

    private async Task LoadLyricsAsync(Track? track)
    {
        lyricsCancellation?.Cancel();
        lyricsCancellation?.Dispose();
        var cancellation = CancellationTokenSource.CreateLinkedTokenSource(lifetime.Token);
        lyricsCancellation = cancellation;
        CurrentLyrics = new([]);
        currentLyric = -1;
        Changed(nameof(CurrentLyrics));
        Changed(nameof(HasLyrics));
        Changed(nameof(AreLyricsVisible));
        UpdatePanelLayout();
        if (track is null) return;
        try {
            LyricsDocument result = await Lyrics.LoadAsync(track.FilePath, cancellation.Token);
            if (cancellation.IsCancellationRequested || SelectedTrack != track) return;
            CurrentLyrics = result;
            Changed(nameof(CurrentLyrics));
            Changed(nameof(HasLyrics));
            Changed(nameof(AreLyricsVisible));
            if (result.Warning is { } warning) Status = warning;
            UpdatePanelLayout();
            UpdateLyrics();
        }
        catch (OperationCanceledException) when (cancellation.IsCancellationRequested) { }
    }

    private void UpdateLyrics()
    {
        int index = CurrentLyrics.FindLine(playback.Current?.Id == SelectedTrack?.Id ? playback.Position : -1);
        if (index == currentLyric) return;
        if (currentLyric >= 0) CurrentLyrics.Lines[currentLyric].IsCurrent = false;
        currentLyric = index;
        if (index >= 0) {
            LyricLine line = CurrentLyrics.Lines[index];
            line.IsCurrent = true;
            CenterCurrentLyric();
        }
    }

    private void Lyrics_SizeChanged(object sender, SizeChangedEventArgs e) => CenterCurrentLyric();

    private void CenterCurrentLyric()
    {
        if (currentLyric < 0 || !LyricsList.IsVisible || lifetime.IsCancellationRequested) return;
        LyricLine line = CurrentLyrics.Lines[currentLyric];
        LyricsList.ScrollIntoView(line);
        Dispatcher.BeginInvoke(DispatcherPriority.Loaded, () => {
            if (currentLyric < 0 || CurrentLyrics.Lines[currentLyric] != line ||
                lifetime.IsCancellationRequested || !LyricsList.IsVisible) return;
            LyricsList.UpdateLayout();
            if (LyricsList.ItemContainerGenerator.ContainerFromItem(line) is ListBoxItem item &&
                FindParent<ScrollViewer>(item) is { } viewer) {
                double center = item.TranslatePoint(new Point(0, item.ActualHeight / 2), viewer).Y;
                viewer.ScrollToVerticalOffset(Math.Clamp(viewer.VerticalOffset + center - viewer.ViewportHeight / 2,
                    0, viewer.ScrollableHeight));
            }
        });
    }

    private void SaveSoon()
    {
        if (!ready) return;
        settingsTimer.Stop();
        settingsTimer.Start();
    }

    private void NewPlaylist_Click(object sender, RoutedEventArgs e)
    {
        var dialog = new PlaylistDialog(Settings, Playlists.Select(p => p.Name)) { Owner = this };
        if (dialog.ShowDialog() != true) return;
        Safe(() => {
            EnsureUniqueName(dialog.PlaylistName, null);
            var playlist = new Playlist { Name = dialog.PlaylistName, Tracks = new(dialog.Tracks) };
            playlist.Renumber();
            store.Save(playlist);
            Playlists.Add(playlist);
            Settings.PlaylistOrder = Playlists.Select(p => p.Id).ToList();
            SaveSoon();
            SelectedPlaylist = playlist;
            Changed(nameof(LibrarySummary));
            Status = $"Created \"{playlist.Name}\"";
        });
    }

    private void EnsureUniqueName(string name, Playlist? except)
    {
        if (Playlists.Any(p => p != except && string.Equals(p.Name, name, StringComparison.OrdinalIgnoreCase))) {
            throw new InvalidOperationException("A playlist with that name already exists.");
        }
    }

    private void PlaylistMenu_Click(object sender, RoutedEventArgs e)
    {
        if (sender is not Button { Tag: Playlist playlist } button) return;
        var menu = new ContextMenu { PlacementTarget = button, Placement = PlacementMode.Bottom };
        var rename = new MenuItem { Header = "Rename..." };
        rename.Click += (_, _) => RenamePlaylist(playlist);
        var delete = new MenuItem { Header = "Delete playlist..." };
        delete.Click += (_, _) => DeletePlaylist(playlist);
        menu.Items.Add(rename);
        menu.Items.Add(delete);
        button.ContextMenu = menu;
        menu.IsOpen = true;
        e.Handled = true;
    }

    private void RenamePlaylist(Playlist playlist)
    {
        var dialog = new NameDialog(playlist.Name) { Owner = this };
        if (dialog.ShowDialog() != true) return;
        Safe(() => {
            EnsureUniqueName(dialog.Value, playlist);
            var candidate = new Playlist { Id = playlist.Id, Name = dialog.Value, Tracks = playlist.Tracks };
            store.Save(candidate);
            playlist.Name = candidate.Name;
            Changed(nameof(PlaylistHeading));
            Changed(nameof(NowPlaying));
            Status = $"Renamed playlist to \"{playlist.Name}\"";
        });
    }

    private void DeletePlaylist(Playlist playlist)
    {
        if (MessageBox.Show(this, $"Delete playlist \"{playlist.Name}\"?\n\nYour audio files will not be deleted.",
            "Delete playlist", MessageBoxButton.YesNo, MessageBoxImage.Question, MessageBoxResult.No) != MessageBoxResult.Yes) return;
        Safe(() => {
            store.Delete(playlist);
            if (playingPlaylist == playlist) {
                playback.Close();
                playingPlaylist = null;
                order.Reset();
            }
            Playlists.Remove(playlist);
            Settings.Forget(playlist.Id);
            Settings.PlaylistOrder = Playlists.Select(p => p.Id).ToList();
            SaveSoon();
            if (SelectedPlaylist is null || SelectedPlaylist == playlist) SelectedPlaylist = Playlists.FirstOrDefault();
            Changed(nameof(LibrarySummary));
            Changed(nameof(NowPlaying));
            Status = "Playlist deleted; audio files kept";
        });
    }

    private void Playlist_SelectionChanged(object sender, SelectionChangedEventArgs e)
    {
        if (!ready) return;
        SelectedTrack = RememberedTrack();
        if (SelectedTrack is { } track) {
            Dispatcher.BeginInvoke(DispatcherPriority.Loaded, () => {
                if (SelectedTrack == track && !lifetime.IsCancellationRequested) FileGrid.ScrollIntoView(track);
            });
        }
        Settings.SelectedPlaylist = SelectedPlaylist?.Id;
        SaveSoon();
    }

    private void File_SelectionChanged(object sender, SelectionChangedEventArgs e)
    {
        RefreshInfo();
        Changed(nameof(CanEditFiles));
    }

    // The playlist's remembered selection; older settings only know the last played track.
    private Track? RememberedTrack()
    {
        if (SelectedPlaylist is not { } playlist) return null;
        Guid? id = Settings.Recall(playlist.Id)?.Track ??
            (playlist.Id == Settings.LastPlayedPlaylist ? Settings.LastPlayedTrack : null);
        return playlist.Tracks.FirstOrDefault(t => t.Id == id) ?? playlist.Tracks.FirstOrDefault();
    }

    private void RememberSelection(Track? track)
    {
        if (!ready || track is null || SelectedPlaylist is not { } playlist || !playlist.Tracks.Contains(track)) return;
        PlaylistMemory? memory = Settings.Recall(playlist.Id);
        double position = playback.Current == track && !playback.IsOpening && !resuming ? playback.Position :
            memory?.Track == track.Id ? memory.Position : 0;
        Settings.Remember(playlist.Id, track.Id, position);
        SaveSoon();
    }

    // Keeps the playing playlist's memory at the current position while it still refers to the playing track.
    private void RememberPlayingPosition()
    {
        if (resuming || playback.IsOpening || playback.Current is not { } track || playingPlaylist is not { } playlist) return;
        if (Settings.Recall(playlist.Id) is { } memory && memory.Track == track.Id) memory.Position = playback.Position;
    }

    private void Panels_SizeChanged(object sender, SizeChangedEventArgs e)
    {
        UpdatePanelLayout();
    }

    private double FilePanelFraction => Settings.InfoExpanded
        ? FilePanelRow.Height.Value / (FilePanelRow.Height.Value + InfoPanelRow.Height.Value)
        : expandedFilePanelFraction;

    private void Info_Click(object sender, RoutedEventArgs e)
    {
        if (Settings.InfoExpanded) expandedFilePanelFraction = FilePanelFraction;
        Settings.InfoExpanded = !Settings.InfoExpanded;
        UpdateInfoVisibility();
        SaveSoon();
    }

    private void UpdateInfoVisibility()
    {
        InfoDetails.Visibility = Settings.InfoExpanded ? Visibility.Visible : Visibility.Collapsed;
        InfoDivider.Visibility = Settings.InfoExpanded ? Visibility.Visible : Visibility.Collapsed;
        InfoDividerRow.Height = new GridLength(Settings.InfoExpanded ? 7 : 0);
        FilePanelRow.Height = new GridLength(Settings.InfoExpanded ? expandedFilePanelFraction : 1, GridUnitType.Star);
        InfoPanelRow.MinHeight = 0;
        InfoPanelRow.Height = Settings.InfoExpanded
            ? new GridLength(1 - expandedFilePanelFraction, GridUnitType.Star) : GridLength.Auto;
        InfoButton.Content = Settings.InfoExpanded ? "\uE70D" : "\uE70E";
        string action = Settings.InfoExpanded ? "Hide file information" : "Show file information";
        InfoButton.ToolTip = action;
        System.Windows.Automation.AutomationProperties.SetName(InfoButton, action);
        System.Windows.Automation.AutomationProperties.SetItemStatus(InfoButton, Settings.InfoExpanded ? "Expanded" : "Collapsed");
        ShowLyricsMenu.IsChecked = Settings.ShowLyrics;
        UpdatePanelLayout();
        CenterCurrentLyric();
    }

    private void Lyrics_Click(object sender, RoutedEventArgs e)
    {
        Settings.ShowLyrics = ShowLyricsMenu.IsChecked;
        Changed(nameof(AreLyricsVisible));
        UpdatePanelLayout();
        CenterCurrentLyric();
        SaveSoon();
    }

    private void UpdatePanelLayout()
    {
        if (MainPanels is null || FilePanelColumn is null || MainPanels.ActualWidth <= 0 || ActualWidth <= 0) return;
        MinWidth = Math.Max(900, Math.Ceiling(PlaylistColumn.ActualWidth + 7 + FilePanelColumn.MinWidth +
            ActualWidth - MainPanels.ActualWidth));
        if (InfoPanel is null || LyricsPanel is null) return;
        // Star-column layout can round an exact breakpoint a few floating-point units downward.
        bool beside = InfoPanel.ActualWidth + 0.000001 >= 2 * FilePanelColumn.MinWidth;
        Grid.SetColumnSpan(MetadataPanel, beside && AreLyricsVisible ? 1 : 2);
        Grid.SetColumn(LyricsPanel, beside ? 1 : 0);
        Grid.SetRow(LyricsPanel, beside ? 0 : 1);
        Grid.SetColumnSpan(LyricsPanel, beside ? 1 : 2);
        LyricsPanel.Margin = beside ? new Thickness(16, 0, 0, 0) : new Thickness(0, 12, 0, 0);
        InfoPanelRow.MinHeight = !Settings.InfoExpanded ? 0 : AreLyricsVisible && !beside ? 400 : 270;
        MinHeight = Math.Max(620, Math.Ceiling(FilePanelRow.MinHeight + InfoDividerRow.Height.Value + InfoPanelRow.MinHeight +
            ActualHeight - MainPanels.ActualHeight));
        LyricsList.Height = Math.Max(100, InfoPanel.ActualHeight - PlaybackControls.ActualHeight - 36 -
            (beside ? 0 : MetadataPanel.ActualHeight + 12));
    }

    private async void AddFiles_Click(object sender, RoutedEventArgs e)
    {
        if (SelectedPlaylist is null) {
            NewPlaylist_Click(sender, e);
            return;
        }
        var dialog = new OpenFileDialog { Filter = AudioFiles.Filter, Multiselect = true, Title = "Add files to playlist" };
        if (dialog.ShowDialog(this) == true) await AddPathsAsync(dialog.FileNames);
    }

    public async Task AddPathsAsync(IEnumerable<string> paths)
    {
        Playlist? target = SelectedPlaylist;
        if (target is null) {
            Status = "Create or select a playlist before adding files";
            return;
        }
        Status = "Reading audio information...";
        try {
            ImportResult result = await TrackImporter.ImportAsync(paths, target.Tracks.Select(t => t.FilePath), Settings, lifetime.Token);
            if (lifetime.IsCancellationRequested || !Playlists.Contains(target)) return;
            Safe(() => {
                var added = result.Tracks.Where(t => !target.Tracks.Any(existing =>
                    string.Equals(existing.FilePath, t.FilePath, StringComparison.OrdinalIgnoreCase))).ToList();
                var candidate = new Playlist { Id = target.Id, Name = target.Name, Tracks = new(target.Tracks.Concat(added)) };
                store.Save(candidate);
                foreach (Track track in added) target.Tracks.Add(track);
                target.Renumber();
                if (target == SelectedPlaylist && SelectedTrack is null) SelectedTrack = target.Tracks.FirstOrDefault();
                Status = $"Added {added.Count} file(s) to {target.Name}";
            });
            if (result.Warnings.Count > 0) {
                MessageBox.Show(this, string.Join("\n", result.Warnings.Take(15)), "File import notes",
                    MessageBoxButton.OK, MessageBoxImage.Warning);
            }
        }
        catch (OperationCanceledException) when (lifetime.IsCancellationRequested) { }
        catch (Exception ex) when (ex is IOException or UnauthorizedAccessException or COMException) {
            Safe(() => throw new IOException("Cannot add files: " + ex.Message, ex));
        }
    }

    private void Files_DragOver(object sender, DragEventArgs e)
    {
        e.Effects = HasPlaylist && e.Data.GetDataPresent(DataFormats.FileDrop) ? DragDropEffects.Copy : DragDropEffects.None;
        e.Handled = true;
    }

    private async void Files_Drop(object sender, DragEventArgs e)
    {
        if (e.Data.GetData(DataFormats.FileDrop) is string[] paths) await AddPathsAsync(paths);
        e.Handled = true;
    }

    private void RemoveTrack_Click(object sender, RoutedEventArgs e)
    {
        if (sender is FrameworkElement { Tag: Track track }) RemoveTracks([track]);
        e.Handled = true;
    }

    private void RemoveSelected_Click(object sender, RoutedEventArgs e)
    {
        RemoveTracks(FileGrid.SelectedItems.Cast<Track>().ToList());
    }

    private void RemoveTracks(IReadOnlyList<Track> tracks)
    {
        if (SelectedPlaylist is not { } playlist || tracks.Count == 0) return;
        Safe(() => {
            var candidate = new Playlist { Id = playlist.Id, Name = playlist.Name, Tracks = new(playlist.Tracks.Except(tracks)) };
            store.Save(candidate);
            if (playback.Current is { } current && tracks.Contains(current)) {
                playback.Close();
                playingPlaylist = null;
            }
            foreach (Track track in tracks) playlist.Tracks.Remove(track);
            playlist.Renumber();
            Status = $"Removed {tracks.Count} file(s) from playlist; audio files kept";
        });
    }

    private void MoveUp_Click(object sender, RoutedEventArgs e) => MoveTrack(-1);
    private void MoveDown_Click(object sender, RoutedEventArgs e) => MoveTrack(1);

    private void MoveTrack(int offset)
    {
        if (SelectedPlaylist is not { } playlist || SelectedTrack is not { } track) return;
        int index = playlist.Tracks.IndexOf(track);
        int destination = index + offset;
        if (index < 0 || destination < 0 || destination >= playlist.Tracks.Count) return;
        Safe(() => ReorderTracks([track], destination + (offset > 0 ? 1 : 0)));
    }

    private void File_RightClick(object sender, MouseButtonEventArgs e)
    {
        var row = FindParent<DataGridRow>(e.OriginalSource as DependencyObject);
        if (row?.Item is Track track && !row.IsSelected) {
            FileGrid.SelectedItem = track;
        }
    }

    private static T? FindParent<T>(DependencyObject? element) where T : DependencyObject
    {
        while (element is not null) {
            if (element is T result) return result;
            element = element is Visual or System.Windows.Media.Media3D.Visual3D
                ? VisualTreeHelper.GetParent(element) : LogicalTreeHelper.GetParent(element);
        }
        return null;
    }

    private async void File_DoubleClick(object sender, MouseButtonEventArgs e)
    {
        if (FindParent<Button>(e.OriginalSource as DependencyObject) is not null) return;
        if (FindParent<DataGridRow>(e.OriginalSource as DependencyObject)?.Item is Track track) {
            await PlayAsync(track, SelectedPlaylist);
        }
    }

    private async void PlaySelected_Click(object sender, RoutedEventArgs e)
    {
        if (SelectedTrack is { } track) await PlayAsync(track, SelectedPlaylist);
    }

    private async Task PlayAsync(Track track, Playlist? playlist, bool recordSelection = true, bool resume = true)
    {
        if (playlist is null) return;
        RememberPlayingPosition();
        // User-started playback of a playlist's remembered track continues where it was left; replaying the open file restarts it.
        double start = resume && playback.Current != track && Settings.Recall(playlist.Id) is { } memory &&
            memory.Track == track.Id ? memory.Position : 0;
        if (playingPlaylist != playlist) {
            order.Reset();
        }
        playingPlaylist = playlist;
        if (recordSelection) order.Select(track.Id);
        Settings.Remember(playlist.Id, track.Id, start);
        resuming = true;
        try {
            await playback.OpenAsync(track, Settings, autoPlay: start <= 0);
            if (start > 0 && playback.Current == track && !playback.IsOpening) {
                if (start < playback.Duration - 0.5) playback.Seek(start);
                else start = 0;
                playback.Toggle();
            }
        }
        finally {
            resuming = false;
        }
        if (playback.Current == track) {
            Settings.LastPlayedPlaylist = playlist.Id;
            Settings.LastPlayedTrack = track.Id;
            RememberPlayingPosition();
            SaveSoon();
            Status = start > 0 ? $"Resuming {track.FileName} at {TimeText.Format(start)}"
                : $"{(playback.IsOpening ? "Opening" : "Playing")} {track.FileName}";
        }
        UpdatePlayback();
    }

    private async void PlayPause_Click(object sender, RoutedEventArgs e)
    {
        if (playback.Current is not null) {
            playback.Toggle();
        }
        else if ((SelectedTrack ?? SelectedPlaylist?.Tracks.FirstOrDefault()) is { } track) {
            await PlayAsync(track, SelectedPlaylist);
        }
    }

    private void Stop_Click(object sender, RoutedEventArgs e) => playback.Stop();
    private void Back_Click(object sender, RoutedEventArgs e) => playback.Seek(playback.Position - 5);
    private void Forward_Click(object sender, RoutedEventArgs e) => playback.Seek(playback.Position + 5);

    private async void Previous_Click(object sender, RoutedEventArgs e)
    {
        await AdvanceAsync(previous: true);
    }

    private async void Next_Click(object sender, RoutedEventArgs e)
    {
        await AdvanceAsync();
    }

    private async void Playback_Ended(object? sender, EventArgs e)
    {
        while (fileEditCompletion is { } edit) await edit.Task;
        if (!lifetime.IsCancellationRequested) await AdvanceAsync(ended: true);
    }

    private async Task AdvanceAsync(bool previous = false, bool ended = false)
    {
        Playlist? playlist = playingPlaylist ?? SelectedPlaylist;
        if (playlist is null) return;
        var ids = playlist.Tracks.Select(t => t.Id).ToList();
        Guid? current = playback.Current?.Id;
        Guid? next = previous ? order.Previous(ids, current, Settings.Mode) : order.Next(ids, current, Settings.Mode, ended);
        if (next is null) {
            playback.Stop();
            Status = Settings.Mode == PlaybackMode.SingleFile ? "End of file" : "End of playlist";
            return;
        }
        Track track = playlist.Tracks.First(t => t.Id == next);
        if (SelectedPlaylist == playlist) {
            SelectedTrack = track;
            FileGrid.ScrollIntoView(track);
        }
        await PlayAsync(track, playlist, recordSelection: false, resume: false);
    }

    private void UpdatePlayback()
    {
        Changed(nameof(NowPlaying));
        Changed(nameof(CanShowPlayingTrack));
        Changed(nameof(PlaybackState));
        RefreshInfo();
        PlayButton.Content = playback.IsPlaying ? "\uE769" : "\uE768";
        PlayButton.ToolTip = playback.IsPlaying ? "Pause (Space)" : "Play (Space)";
        UpdatePosition();
    }

    private void NowPlaying_Click(object sender, RoutedEventArgs e)
    {
        if (playback.Current is not { } track || playingPlaylist is not { } playlist) return;
        SelectTrackInPlaylist(playlist, track);
    }

    internal void SelectTrackInPlaylist(Playlist playlist, Track track)
    {
        SelectedPlaylist = playlist;
        FileGrid.UnselectAll();
        SelectedTrack = track;
        FileGrid.SelectedItem = track;
        FileGrid.ScrollIntoView(track);
        FileGrid.Focus();
    }

    private void UpdatePosition()
    {
        RememberPlayingPosition();
        UpdateLyrics();
        if (seeking) return;
        updatingPosition = true;
        PositionSlider.Maximum = Math.Max(1, playback.Duration);
        PositionSlider.Value = Math.Clamp(playback.Position, 0, PositionSlider.Maximum);
        PositionSlider.IsEnabled = playback.Duration > 0 && !playback.IsOpening;
        TimeDisplay.Text = $"{TimeText.Format(playback.Position)} / {TimeText.Format(playback.Duration)}";
        updatingPosition = false;
    }

    private void Position_Changed(object sender, RoutedPropertyChangedEventArgs<double> e)
    {
        if (updatingPosition || !ready) return;
        TimeDisplay.Text = $"{TimeText.Format(e.NewValue)} / {TimeText.Format(playback.Duration)}";
        if (!seeking) playback.Seek(e.NewValue);
    }

    private double seekOffset;
    private void Position_Down(object sender, MouseButtonEventArgs e)
    {
        if (!PositionSlider.IsEnabled) return;
        PositionSlider.Focus();
        if (!PositionSlider.CaptureMouse()) return;
        seeking = true;
        var track = (System.Windows.Controls.Primitives.Track)PositionSlider.Template.FindName("PART_Track", PositionSlider);
        seekOffset = track.Thumb.IsMouseOver
            ? e.GetPosition(track).X - track.Thumb.TranslatePoint(new Point(track.Thumb.ActualWidth / 2, 0), track).X : 0;
        PositionFromMouse(e);
        e.Handled = true;
    }
    private void Position_Move(object sender, MouseEventArgs e)
    {
        if (seeking && PositionSlider.IsMouseCaptured) PositionFromMouse(e);
    }
    private void PositionFromMouse(MouseEventArgs e)
    {
        var track = (System.Windows.Controls.Primitives.Track)PositionSlider.Template.FindName("PART_Track", PositionSlider);
        Point point = e.GetPosition(track);
        point.X -= seekOffset;
        PositionSlider.Value = Math.Clamp(track.ValueFromPoint(point), PositionSlider.Minimum, PositionSlider.Maximum);
    }
    private void Position_Up(object sender, MouseButtonEventArgs e)
    {
        if (!seeking) return;
        PositionFromMouse(e);
        FinishSeek();
        PositionSlider.ReleaseMouseCapture();
        e.Handled = true;
    }
    private void Position_LostCapture(object sender, MouseEventArgs e) => FinishSeek();

    private void FinishSeek()
    {
        if (!seeking) return;
        seeking = false;
        if (!ready) return;
        playback.Seek(PositionSlider.Value);
        PlayButton.Focus();
    }

    private void Volume_Changed(object sender, RoutedPropertyChangedEventArgs<double> e)
    {
        if (!ready) return;
        Settings.Volume = e.NewValue;
        playback.SetVolume(e.NewValue);
        VolumeText.Text = $"{e.NewValue:P0}";
        MuteButton.Content = e.NewValue == 0 ? "\uE74F" : "\uE767";
        SaveSoon();
    }

    private void Mute_Click(object sender, RoutedEventArgs e)
    {
        if (VolumeSlider.Value > 0) {
            unmutedVolume = VolumeSlider.Value;
            VolumeSlider.Value = 0;
        }
        else {
            VolumeSlider.Value = unmutedVolume;
        }
    }

    private void Mode_Changed(object sender, SelectionChangedEventArgs e) => SaveSoon();

    private async void Settings_Click(object sender, RoutedEventArgs e)
    {
        var dialog = new SettingsDialog(Settings) { Owner = this };
        if (dialog.ShowDialog() != true) return;
        bool rawChanged = dialog.SampleRate != Settings.RawSampleRate || dialog.Channels != Settings.RawChannels ||
            dialog.Bits != Settings.RawBitsPerSample;
        int oldRate = Settings.RawSampleRate;
        int oldChannels = Settings.RawChannels;
        int oldBits = Settings.RawBitsPerSample;
        string oldPath = Settings.WinsapPath;
        AppTheme oldTheme = Settings.Theme;
        AccentScheme oldAccent = Settings.Accent;
        Settings.RawSampleRate = dialog.SampleRate;
        Settings.RawChannels = dialog.Channels;
        Settings.RawBitsPerSample = dialog.Bits;
        Settings.WinsapPath = dialog.WinsapPath;
        Settings.Theme = dialog.SelectedTheme;
        Settings.Accent = dialog.SelectedAccent;
        if (!Safe(() => store.SaveSettings(Settings))) {
            Settings.RawSampleRate = oldRate;
            Settings.RawChannels = oldChannels;
            Settings.RawBitsPerSample = oldBits;
            Settings.WinsapPath = oldPath;
            Settings.Theme = oldTheme;
            Settings.Accent = oldAccent;
            return;
        }
        Appearance.Apply(Settings.Theme, Settings.Accent);
        Changed(nameof(RawStatus));
        if (rawChanged) {
            foreach (Track track in Playlists.SelectMany(p => p.Tracks).Where(t => t.IsRaw)) RefreshRaw(track);
            RefreshInfo();
            if (playback.Current is { IsRaw: true } current) {
                bool resume = playback.IsPlaying;
                await playback.OpenAsync(current, Settings, resume);
            }
        }
        Status = "Settings saved";
    }

    private void RefreshRaw(Track track)
    {
        try {
            PcmWave.ReadMetadata(track, Settings);
            track.Issue = "";
        }
        catch (Exception ex) when (ex is IOException or UnauthorizedAccessException) {
            track.Issue = ex.Message;
        }
    }

    private void OpenWinsap_Click(object sender, RoutedEventArgs e)
    {
        if (SelectedTrack is not { } track) return;
        string? executable = WinsapLauncher.FindExecutable(Settings.WinsapPath);
        if (executable is null) {
            var dialog = new OpenFileDialog { Filter = "WinSap executable (*.exe)|*.exe", Title = "Locate WinSap" };
            if (dialog.ShowDialog(this) != true) return;
            executable = dialog.FileName;
            Settings.WinsapPath = executable;
            SaveSoon();
        }
        Safe(() => {
            Process.Start(WinsapLauncher.CreateStartInfo(executable, track.FilePath));
            Status = $"Sent original file to WinSap: {track.FileName}";
        });
    }

    private void ShowFile_Click(object sender, RoutedEventArgs e)
    {
        if (SelectedTrack is { } track) {
            Safe(() => Process.Start(new ProcessStartInfo("explorer.exe", $"/select,\"{track.FilePath}\"") { UseShellExecute = true }));
        }
    }

    private void OpenLibrary_Click(object sender, RoutedEventArgs e)
    {
        Safe(() => Process.Start(new ProcessStartInfo("explorer.exe", $"\"{store.Root}\"") { UseShellExecute = true }));
    }

    private void Exit_Click(object sender, RoutedEventArgs e) => Close();

    private void About_Click(object sender, RoutedEventArgs e)
    {
        new AboutDialog(store.Root, Icon) { Owner = this }.ShowDialog();
    }

    private void Window_KeyDown(object sender, KeyEventArgs e)
    {
        if (Keyboard.Modifiers == ModifierKeys.Control) {
            if (e.Key == Key.N) NewPlaylist_Click(sender, e);
            else if (e.Key == Key.O) AddFiles_Click(sender, e);
            else if (e.Key == Key.Left) Previous_Click(sender, e);
            else if (e.Key == Key.Right) Next_Click(sender, e);
            else return;
            e.Handled = true;
        }
        else if (Keyboard.Modifiers == ModifierKeys.None &&
            FindParent<TextBoxBase>(e.OriginalSource as DependencyObject) is null &&
            FindParent<ComboBox>(e.OriginalSource as DependencyObject) is null &&
            FindParent<Slider>(e.OriginalSource as DependencyObject) is null &&
            FindParent<ButtonBase>(e.OriginalSource as DependencyObject) is null) {
            if (e.Key == Key.Space) PlayPause_Click(sender, e);
            else if (e.Key == Key.Delete && FileGrid.IsKeyboardFocusWithin) RemoveSelected_Click(sender, e);
            else return;
            e.Handled = true;
        }
    }

    private void Window_Closing(object? sender, CancelEventArgs e)
    {
        if (editingFiles) {
            e.Cancel = true;
            Status = "Wait for file editing to finish before closing WPlayer";
            return;
        }
        settingsTimer.Stop();
        RememberPlayingPosition();
        if (!Safe(() => {
            if (IsLoaded) {
                Settings.Layout = WindowLayout.Capture(this, PlaylistColumn.ActualWidth,
                    FilePanelFraction);
            }
            store.SaveSettings(Settings);
        })) {
            e.Cancel = true;
            return;
        }
        ready = false;
        seeking = false;
        if (PositionSlider.IsMouseCaptured) PositionSlider.ReleaseMouseCapture();
        lifetime.Cancel();
        artworkCancellation?.Cancel();
        lyricsCancellation?.Cancel();
        positionTimer.Stop();
        playback.Dispose();
    }
}
