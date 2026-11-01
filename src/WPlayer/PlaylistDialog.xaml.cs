using System.Collections.ObjectModel;
using System.Windows;
using Microsoft.Win32;

namespace WPlayer;

public partial class PlaylistDialog : Window
{
    private readonly PlayerSettings settings;
    private readonly HashSet<string> existingNames;
    private readonly CancellationTokenSource lifetime = new();
    private int imports;
    public ObservableCollection<Track> Tracks { get; } = [];
    public string PlaylistName => NameBox.Text.Trim();

    public PlaylistDialog(PlayerSettings settings, IEnumerable<string>? existingNames = null)
    {
        this.settings = settings;
        this.existingNames = new HashSet<string>(existingNames ?? [], StringComparer.OrdinalIgnoreCase);
        InitializeComponent();
        Files.ItemsSource = Tracks;
        UpdateCount();
        Loaded += (_, _) => NameBox.Focus();
        Closed += (_, _) => lifetime.Cancel();
    }

    private async void Add_Click(object sender, RoutedEventArgs e)
    {
        var dialog = new OpenFileDialog { Filter = AudioFiles.Filter, Multiselect = true, Title = "Add audio files" };
        if (dialog.ShowDialog(this) == true) {
            await AddAsync(dialog.FileNames);
        }
    }

    public async Task AddAsync(IEnumerable<string> paths)
    {
        imports++;
        SaveButton.IsEnabled = false;
        try {
            var result = await TrackImporter.ImportAsync(paths, Tracks.Select(t => t.FilePath), settings, lifetime.Token);
            if (lifetime.IsCancellationRequested) return;
            foreach (Track track in result.Tracks) {
                if (!Tracks.Any(t => string.Equals(t.FilePath, track.FilePath, StringComparison.OrdinalIgnoreCase))) {
                    Tracks.Add(track);
                }
            }
            UpdateCount();
            if (result.Warnings.Count > 0) {
                MessageBox.Show(this, string.Join("\n", result.Warnings.Take(12)), "File import notes",
                    MessageBoxButton.OK, MessageBoxImage.Warning);
            }
        }
        catch (OperationCanceledException) when (lifetime.IsCancellationRequested) { }
        catch (Exception ex) when (ex is System.IO.IOException or UnauthorizedAccessException or System.Runtime.InteropServices.COMException) {
            MessageBox.Show(this, ex.Message, "Cannot add files", MessageBoxButton.OK, MessageBoxImage.Error);
        }
        finally {
            imports--;
            SaveButton.IsEnabled = imports == 0;
        }
    }

    private void Files_DragOver(object sender, DragEventArgs e)
    {
        e.Effects = e.Data.GetDataPresent(DataFormats.FileDrop) ? DragDropEffects.Copy : DragDropEffects.None;
        e.Handled = true;
    }

    private async void Files_Drop(object sender, DragEventArgs e)
    {
        if (e.Data.GetData(DataFormats.FileDrop) is string[] paths) {
            await AddAsync(paths);
        }
        e.Handled = true;
    }

    private void Remove_Click(object sender, RoutedEventArgs e)
    {
        if (sender is FrameworkElement { Tag: Track track }) Tracks.Remove(track);
        UpdateCount();
    }

    private void UpdateCount()
    {
        for (int i = 0; i < Tracks.Count; i++) Tracks[i].Sequence = i + 1;
        CountText.Text = $"{Tracks.Count} files";
        EmptyText.Visibility = Tracks.Count == 0 ? Visibility.Visible : Visibility.Collapsed;
    }

    private void Save_Click(object sender, RoutedEventArgs e)
    {
        if (string.IsNullOrWhiteSpace(PlaylistName)) {
            MessageBox.Show(this, "Enter a playlist name.", "WPlayer", MessageBoxButton.OK, MessageBoxImage.Information);
            NameBox.Focus();
            return;
        }
        if (existingNames.Contains(PlaylistName)) {
            MessageBox.Show(this, "A playlist with that name already exists. Choose another name.",
                "WPlayer", MessageBoxButton.OK, MessageBoxImage.Information);
            NameBox.Focus();
            return;
        }
        DialogResult = true;
    }
}
