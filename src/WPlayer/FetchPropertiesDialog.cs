using System.IO;
using System.Net.Http;
using System.Text.Json;
using System.Windows;
using System.Windows.Controls;

namespace WPlayer;

internal sealed class FetchPropertiesDialog : Window
{
    internal TextBox FileNameBox { get; } = new() { MaxLength = 200 };
    internal TextBox TitleBox { get; } = new() { MaxLength = 256 };
    internal TextBox ArtistBox { get; } = new() { MaxLength = 256 };
    internal TextBox AlbumBox { get; } = new() { MaxLength = 256 };
    internal CheckBox FileNameCheck { get; } = new() { Content = "File name (without extension)" };
    internal CheckBox TitleCheck { get; } = new() { Content = "Title" };
    internal CheckBox ArtistCheck { get; } = new() { Content = "Artist" };
    internal CheckBox AlbumCheck { get; } = new() { Content = "Album" };
    internal CheckBox LyricsCheck { get; } = new() { Content = "Save selected lyrics as .lrc (replaces existing sidecar)", IsChecked = true };
    internal CheckBox CoverCheck { get; } = new() { Content = "Fetch and save album picture (replaces existing front cover)" };
    internal ListBox Candidates { get; } = new() { DisplayMemberPath = "Description", Height = 95 };
    internal ListBox LyricsList { get; } = new() { DisplayMemberPath = "Description", Height = 95 };
    internal Button SearchButton { get; } = new() { Content = "Refresh lyrics list", HorizontalAlignment = HorizontalAlignment.Left };
    internal Button SaveButton { get; } = new() { Content = "Save", MinWidth = 85 };
    internal TextBlock StatusText { get; } = new() { TextWrapping = TextWrapping.Wrap, Margin = new Thickness(0, 8, 0, 0) };
    internal Task Searching { get; private set; } = Task.CompletedTask;
    internal Task Saving { get; private set; } = Task.CompletedTask;
    private readonly CancellationTokenSource cancellation = new();
    private IReadOnlyList<SongMatch> matches = [];
    private bool selecting, busy, closeRequested;
    private readonly Track track;
    private readonly ISongLookup lookup;
    private readonly Func<MetadataEdit, CancellationToken, Task> apply;
    private readonly StackPanel fields;

    internal FetchPropertiesDialog(Track track, ISongLookup lookup, Func<MetadataEdit, CancellationToken, Task> apply)
    {
        this.track = track; this.lookup = lookup; this.apply = apply;
        Title = "Fetch property";
        Width = 850; Height = 790; MinWidth = 650; MinHeight = 500;
        WindowStartupLocation = WindowStartupLocation.CenterOwner;
        ShowInTaskbar = false;
        SetResourceReference(StyleProperty, typeof(Window));
        var root = new DockPanel { Margin = new Thickness(18) };
        var footer = new StackPanel();
        DockPanel.SetDock(footer, Dock.Bottom);
        footer.Children.Add(StatusText);
        var buttons = new StackPanel { Orientation = Orientation.Horizontal, HorizontalAlignment = HorizontalAlignment.Right };
        var cancel = new Button { Content = "Cancel", MinWidth = 85 };
        cancel.Click += (_, _) => Close();
        buttons.Children.Add(cancel); buttons.Children.Add(SaveButton); footer.Children.Add(buttons);
        root.Children.Add(footer);
        fields = new StackPanel();
        root.Children.Add(new ScrollViewer { Content = fields, VerticalScrollBarVisibility = ScrollBarVisibility.Auto });
        Content = root;
        AddNote("Online lookup is only run on request. Song title, artist and album are sent to LRCLIB; duration is compared locally. " +
            "picture lookup uses MusicBrainz / Cover Art Archive. No audio or full paths are uploaded.");
        AddNote("Choose a possible match, review the values, and check only what to save. Scores are name/duration " +
            "similarity, not a guarantee. Saving stops playback if this file is currently open.");
        SongQuery query = SongQuery.FromTrack(track);
        FileNameBox.Text = Path.GetFileNameWithoutExtension(track.FilePath);
        TitleBox.Text = query.Title; ArtistBox.Text = query.Artist; AlbumBox.Text = query.Album;
        var form = new Grid();
        form.ColumnDefinitions.Add(new() { Width = new GridLength(220) });
        form.ColumnDefinitions.Add(new());
        foreach (var (check, box) in new[] { (FileNameCheck, FileNameBox), (TitleCheck, TitleBox),
            (ArtistCheck, ArtistBox), (AlbumCheck, AlbumBox) }) {
            int row = form.RowDefinitions.Count;
            form.RowDefinitions.Add(new() { Height = GridLength.Auto });
            check.Margin = new Thickness(0, 6, 8, 6); box.Margin = new Thickness(0, 3, 0, 3);
            Grid.SetRow(check, row); Grid.SetRow(box, row); Grid.SetColumn(box, 1);
            form.Children.Add(check); form.Children.Add(box);
            System.Windows.Automation.AutomationProperties.SetName(box, (string)check.Content);
        }
        foreach (CheckBox check in new[] { TitleCheck, ArtistCheck, AlbumCheck }) {
            check.IsEnabled = !track.IsRaw; check.IsChecked = !track.IsRaw;
        }
        CoverCheck.IsEnabled = !track.IsRaw;
        FileNameBox.IsEnabled = false;
        FileNameCheck.Checked += (_, _) => FileNameBox.IsEnabled = true;
        FileNameCheck.Unchecked += (_, _) => FileNameBox.IsEnabled = false;
        fields.Children.Add(form);
        fields.Children.Add(SearchButton);
        AddNote("Possible properties (LRCLIB)");
        fields.Children.Add(Candidates);
        AddNote("Possible lyrics - select a version to preview");
        fields.Children.Add(LyricsList);
        var preview = new TextBox { IsReadOnly = true, Height = 135, TextWrapping = TextWrapping.Wrap,
            VerticalScrollBarVisibility = ScrollBarVisibility.Auto };
        fields.Children.Add(preview);
        fields.Children.Add(LyricsCheck); fields.Children.Add(CoverCheck);
        if (track.IsRaw) AddNote("RAW/PCM can save its file name and an .lrc sidecar, but has no embedded tags or picture storage.");
        Candidates.SelectionChanged += (_, _) => {
            if (Candidates.SelectedItem is not SongMatch match) return;
            selecting = true;
            TitleBox.Text = match.Song.Title; ArtistBox.Text = match.Song.Artist; AlbumBox.Text = match.Song.Album;
            selecting = false;
            LyricsList.ItemsSource = matches.Where(m => m.Song.LyricsText.Length > 0).ToArray();
            LyricsList.SelectedItem = match.Song.LyricsText.Length > 0 ? match : null;
        };
        LyricsList.SelectionChanged += (_, _) => preview.Text =
            LyricsList.SelectedItem is SongMatch lyric ? lyric.Song.LyricsText : "";
        foreach (TextBox box in new[] { TitleBox, ArtistBox, AlbumBox }) box.TextChanged += (_, _) => {
            if (selecting) return;
            Candidates.SelectedItem = null;
            LyricsList.ItemsSource = null;
            StatusText.Text = "Properties changed. Refresh lyrics list to search with these values.";
        };
        SearchButton.Click += (_, _) => Searching = SearchAsync();
        SaveButton.Click += (_, _) => Saving = SaveAsync();
        Loaded += (_, _) => Searching = SearchAsync();
        Closing += (_, e) => {
            cancellation.Cancel();
            if (busy) { closeRequested = true; e.Cancel = true; StatusText.Text = "Cancelling; finishing any file commit already in progress..."; }
        };
        Closed += (_, _) => cancellation.Dispose();
    }

    private void AddNote(string text) => fields.Children.Add(new TextBlock {
        Text = text, TextWrapping = TextWrapping.Wrap, Margin = new Thickness(0, 5, 0, 7)
    });

    private SongQuery Query() => new(TitleBox.Text.Trim(), ArtistBox.Text.Trim(), AlbumBox.Text.Trim(), track.DurationSeconds);

    private async Task SearchAsync()
    {
        if (busy) return;
        SetBusy(true);
        StatusText.Text = "Searching LRCLIB...";
        Candidates.ItemsSource = null; LyricsList.ItemsSource = null;
        try {
            matches = await lookup.SearchAsync(Query(), cancellation.Token);
            Candidates.ItemsSource = matches;
            LyricsList.ItemsSource = matches.Where(m => m.Song.LyricsText.Length > 0).ToArray();
            StatusText.Text = matches.Count == 0 ? "No candidates found. Adjust the title/artist and refresh." :
                $"{matches.Count} candidate(s). Select a match to fill its properties; nothing is saved yet.";
        }
        catch (OperationCanceledException) { StatusText.Text = cancellation.IsCancellationRequested ? "Cancelled." : "The online request timed out. Refresh to retry."; }
        catch (Exception ex) when (IsExpectedError(ex)) { StatusText.Text = "Lookup failed: " + ex.Message; }
        finally { Finish(); }
    }

    private async Task SaveAsync()
    {
        if (busy) return;
        SetBusy(true);
        StatusText.Text = "Preparing the selected changes...";
        try {
            string? lyrics = LyricsCheck.IsChecked == true && LyricsList.SelectedItem is SongMatch lyric ? lyric.Song.LyricsText : null;
            byte[]? artwork = null;
            if (CoverCheck.IsChecked == true) {
                SongQuery query = Query();
                artwork = await lookup.GetCoverAsync(new(0, query.Title, query.Artist, query.Album, query.Duration), cancellation.Token);
                if (artwork is null) throw new InvalidOperationException("No exact album/artist cover was found. Uncheck the picture option to save other changes.");
            }
            var edit = new MetadataEdit(
                FileNameCheck.IsChecked == true ? FileNameBox.Text : null,
                TitleCheck.IsChecked == true ? TitleBox.Text : null,
                ArtistCheck.IsChecked == true ? ArtistBox.Text : null,
                AlbumCheck.IsChecked == true ? AlbumBox.Text : null,
                lyrics, artwork, ReplaceLyrics: lyrics is not null, ReplaceArtwork: artwork is not null);
            await apply(edit, cancellation.Token);
            busy = false;
            DialogResult = true;
        }
        catch (OperationCanceledException) { StatusText.Text = cancellation.IsCancellationRequested ? "Cancelled." : "The online request timed out. No changes were saved."; }
        catch (Exception ex) when (IsExpectedError(ex)) { StatusText.Text = "Save failed: " + ex.Message; }
        finally { Finish(); }
    }

    private void SetBusy(bool value)
    {
        busy = value; fields.IsEnabled = !value; SaveButton.IsEnabled = !value;
    }

    private void Finish()
    {
        SetBusy(false);
        if (closeRequested && IsVisible) Close();
    }

    internal static bool IsExpectedError(Exception ex) => ex is IOException or InvalidDataException or UnauthorizedAccessException or
        HttpRequestException or JsonException or InvalidOperationException or NotSupportedException or ArgumentException or
        System.Runtime.InteropServices.COMException or System.Text.RegularExpressions.RegexMatchTimeoutException;
}
