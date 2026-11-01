using System.IO;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Automation;

namespace WPlayer;

internal sealed class FilePropertiesDialog : Window
{
    internal CheckBox FileNameCheck { get; } = new() { Content = "File name (without extension)" };
    internal CheckBox TitleCheck { get; } = new() { Content = "Title" };
    internal CheckBox ArtistCheck { get; } = new() { Content = "Artist" };
    internal CheckBox AlbumCheck { get; } = new() { Content = "Album" };
    internal TextBox FileNameBox { get; } = new() { MaxLength = 200 };
    internal TextBox TitleBox { get; } = new() { MaxLength = 4096 };
    internal TextBox ArtistBox { get; } = new() { MaxLength = 4096 };
    internal TextBox AlbumBox { get; } = new() { MaxLength = 4096 };
    internal Button SaveButton { get; } = new() { Content = "Save", IsDefault = true, MinWidth = 85 };
    internal Task Saving { get; private set; } = Task.CompletedTask;
    private bool saving;

    internal FilePropertiesDialog(IReadOnlyList<Track> tracks, bool closesPlayback,
        Func<MetadataEdit, Task> apply)
    {
        Title = tracks.Count == 1 ? "Edit file properties" : $"Edit {tracks.Count} files";
        Width = 580;
        SizeToContent = SizeToContent.Height;
        ResizeMode = ResizeMode.NoResize;
        WindowStartupLocation = WindowStartupLocation.CenterOwner;
        ShowInTaskbar = false;
        SetResourceReference(StyleProperty, typeof(Window));
        var panel = new StackPanel { Margin = new Thickness(20) };
        panel.Children.Add(new TextBlock {
            Text = tracks.Count == 1 ? tracks[0].FilePath : $"{tracks.Count} selected files",
            TextWrapping = TextWrapping.Wrap, Margin = new Thickness(0, 0, 0, 12)
        });
        panel.Children.Add(new TextBlock {
            Text = "Check only the fields to change. A checked, empty metadata field clears that tag. " +
                "Changes are written to the audio files, not just the playlist.",
            TextWrapping = TextWrapping.Wrap, Margin = new Thickness(0, 0, 0, 10)
        });
        bool single = tracks.Count == 1;
        bool tags = tracks.All(t => !t.IsRaw);
        FileNameCheck.IsEnabled = single;
        TitleCheck.IsEnabled = single && tags;
        ArtistCheck.IsEnabled = tags;
        AlbumCheck.IsEnabled = tags;
        FileNameBox.Text = single ? Path.GetFileNameWithoutExtension(tracks[0].FilePath) : "";
        TitleBox.Text = single ? tracks[0].Title : "";
        ArtistBox.Text = CommonValue(tracks.Select(t => t.Artist));
        AlbumBox.Text = CommonValue(tracks.Select(t => t.Album));
        foreach (var (check, box) in new[] { (FileNameCheck, FileNameBox), (TitleCheck, TitleBox),
            (ArtistCheck, ArtistBox), (AlbumCheck, AlbumBox) }) {
            check.Margin = new Thickness(0, 8, 0, 4);
            box.IsEnabled = false;
            AutomationProperties.SetName(box, ReferenceEquals(check, FileNameCheck) ? "File name" : (string)check.Content);
            check.Checked += (_, _) => { box.IsEnabled = true; UpdateSave(); };
            check.Unchecked += (_, _) => { box.IsEnabled = false; UpdateSave(); };
            panel.Children.Add(check);
            panel.Children.Add(box);
        }
        var notes = new List<string>();
        if (!single) notes.Add("File name and Title are single-file only. Artist and Album apply the same value to every selected file.");
        if (!tags) notes.Add("RAW/PCM files have no embedded tags; only a single file's name can be changed.");
        if (closesPlayback) notes.Add("Saving these edits stops and closes the currently open track.");
        if (notes.Count > 0) panel.Children.Add(new TextBlock {
            Text = string.Join("\n", notes), TextWrapping = TextWrapping.Wrap, Margin = new Thickness(0, 12, 0, 0)
        });
        var error = new TextBlock { TextWrapping = TextWrapping.Wrap, Margin = new Thickness(0, 12, 0, 0) };
        error.SetResourceReference(TextBlock.ForegroundProperty, "Error");
        panel.Children.Add(error);
        var buttons = new StackPanel {
            Orientation = Orientation.Horizontal, HorizontalAlignment = HorizontalAlignment.Right,
            Margin = new Thickness(0, 12, 0, 0)
        };
        var cancel = new Button { Content = "Cancel", IsCancel = true, MinWidth = 85 };
        buttons.Children.Add(cancel);
        buttons.Children.Add(SaveButton);
        panel.Children.Add(buttons);
        Content = panel;
        UpdateSave();
        SaveButton.Click += async (_, _) => {
            if (saving) return;
            MetadataEdit edit = GetEdit();
            saving = true;
            SaveButton.IsEnabled = cancel.IsEnabled = false;
            panel.IsEnabled = false;
            error.SetResourceReference(TextBlock.ForegroundProperty, "Muted");
            error.Text = "Saving...";
            try {
                Saving = apply(edit);
                await Saving;
                saving = false;
                DialogResult = true;
            }
            catch (Exception ex) when (ex is IOException or UnauthorizedAccessException or
                InvalidOperationException or NotSupportedException or ArgumentException or System.Runtime.InteropServices.COMException) {
                error.SetResourceReference(TextBlock.ForegroundProperty, "Error");
                error.Text = ex.Message;
            }
            finally {
                saving = false;
                panel.IsEnabled = true;
                cancel.IsEnabled = true;
                UpdateSave();
            }
        };
        Closing += (_, e) => e.Cancel = saving;
    }

    private static string CommonValue(IEnumerable<string> values)
    {
        string[] distinct = values.Distinct(StringComparer.Ordinal).Take(2).ToArray();
        return distinct.Length == 1 ? distinct[0] : "";
    }

    private MetadataEdit GetEdit() => new(
        FileNameCheck.IsChecked == true ? FileNameBox.Text : null,
        TitleCheck.IsChecked == true ? TitleBox.Text : null,
        ArtistCheck.IsChecked == true ? ArtistBox.Text : null,
        AlbumCheck.IsChecked == true ? AlbumBox.Text : null);

    private void UpdateSave() => SaveButton.IsEnabled = !saving && new[] {
        FileNameCheck, TitleCheck, ArtistCheck, AlbumCheck }.Any(check => check.IsChecked == true);
}
