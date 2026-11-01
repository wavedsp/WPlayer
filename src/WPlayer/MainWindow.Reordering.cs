using System.Windows;
using System.Windows.Controls;
using System.Windows.Controls.Primitives;
using System.Windows.Documents;
using System.Windows.Input;
using System.Windows.Media;
using System.Windows.Data;

namespace WPlayer;

public partial class MainWindow
{
    internal sealed record ReorderDrag(MainWindow Owner, Playlist? Playlist, object Item);
    internal const string ReorderFormat = "WPlayer.InternalReorder";
    private Point dragStart;
    private ReorderDrag? dragCandidate;
    private Track? pendingSingleSelection;
    private InsertionAdorner? insertionAdorner;

    private void Reorder_MouseDown(object sender, MouseButtonEventArgs e)
    {
        dragCandidate = null;
        pendingSingleSelection = null;
        if (Keyboard.Modifiers != ModifierKeys.None ||
            FindParent<ButtonBase>(e.OriginalSource as DependencyObject) is not null ||
            FindParent<ScrollBar>(e.OriginalSource as DependencyObject) is not null) return;
        if (sender == PlaylistList &&
            FindParent<ListBoxItem>(e.OriginalSource as DependencyObject)?.DataContext is Playlist playlist) {
            dragCandidate = new(this, null, playlist);
        }
        else if (sender == FileGrid &&
            FindParent<DataGridRow>(e.OriginalSource as DependencyObject)?.Item is Track track) {
            dragCandidate = new(this, SelectedPlaylist, track);
            if (FileGrid.SelectedItems.Count > 1 && FileGrid.SelectedItems.Contains(track)) {
                pendingSingleSelection = track;
                FileGrid.Focus();
                e.Handled = true;
            }
        }
        dragStart = e.GetPosition((IInputElement)sender);
    }

    private void Reorder_MouseUp(object sender, MouseButtonEventArgs e)
    {
        if (pendingSingleSelection is { } track) {
            FileGrid.SelectedItems.Clear();
            FileGrid.SelectedItem = track;
        }
        pendingSingleSelection = null;
        dragCandidate = null;
    }

    private void Reorder_MouseMove(object sender, MouseEventArgs e)
    {
        if (dragCandidate is not { } candidate || e.LeftButton != MouseButtonState.Pressed) return;
        Point position = e.GetPosition((IInputElement)sender);
        if (Math.Abs(position.X - dragStart.X) < SystemParameters.MinimumHorizontalDragDistance &&
            Math.Abs(position.Y - dragStart.Y) < SystemParameters.MinimumVerticalDragDistance) return;
        dragCandidate = null;
        pendingSingleSelection = null;
        object payload = candidate.Playlist is null ? candidate.Item : FileGrid.SelectedItems.Cast<Track>().ToArray();
        try {
            DragDrop.DoDragDrop((DependencyObject)sender,
                new DataObject(ReorderFormat, candidate with { Item = payload }), DragDropEffects.Move);
        }
        finally {
            ClearInsertion();
        }
        e.Handled = true;
    }

    private bool GetReorderTarget(object sender, DragEventArgs e, out ReorderDrag? drag,
        out int index, out FrameworkElement? row, out bool after)
    {
        drag = e.Data.GetData(ReorderFormat) as ReorderDrag;
        index = 0;
        row = null;
        after = false;
        if (drag?.Owner != this) return false;
        if (sender == PlaylistList && drag.Playlist is null && drag.Item is Playlist playlist && Playlists.Contains(playlist)) {
            row = FindParent<ListBoxItem>(e.OriginalSource as DependencyObject);
            index = row?.DataContext is Playlist target ? Playlists.IndexOf(target) : Playlists.Count;
        }
        else if (sender == FileGrid && drag.Playlist is { } source && source == SelectedPlaylist &&
            drag.Item is Track[] tracks && tracks.Length > 0 && tracks.All(source.Tracks.Contains)) {
            if (FindParent<DataGridColumnHeader>(e.OriginalSource as DependencyObject) is not null) return false;
            row = FindParent<DataGridRow>(e.OriginalSource as DependencyObject);
            index = row is DataGridRow { Item: Track target } ? source.Tracks.IndexOf(target) : source.Tracks.Count;
        }
        else return false;
        after = row is not null && e.GetPosition(row).Y > row.ActualHeight / 2;
        if (after) index++;
        return true;
    }

    private void Reorder_DragOver(object sender, DragEventArgs e)
    {
        if (!e.Data.GetDataPresent(ReorderFormat)) return;
        e.Effects = DragDropEffects.None;
        ClearInsertion();
        if (GetReorderTarget(sender, e, out _, out _, out FrameworkElement? row, out bool after)) {
            e.Effects = DragDropEffects.Move;
            var control = (FrameworkElement)sender;
            double y = row is null ? control.ActualHeight - 2 :
                row.TranslatePoint(new Point(0, after ? row.ActualHeight : 0), control).Y;
            insertionAdorner = new InsertionAdorner(control, y, (Brush)FindResource("AccentText"));
            AdornerLayer.GetAdornerLayer(control)?.Add(insertionAdorner);
            if (FindVisualChild<ScrollViewer>(control) is { } viewer) {
                double mouseY = e.GetPosition(viewer).Y;
                if (mouseY < 24) viewer.LineUp();
                else if (mouseY > viewer.ActualHeight - 24) viewer.LineDown();
            }
        }
        e.Handled = true;
    }

    private void Reorder_Drop(object sender, DragEventArgs e)
    {
        if (!e.Data.GetDataPresent(ReorderFormat)) return;
        ClearInsertion();
        e.Effects = DragDropEffects.None;
        if (GetReorderTarget(sender, e, out ReorderDrag? drag, out int index, out _, out _)) {
            if (Safe(() => {
                if (drag!.Item is Playlist playlist) ReorderPlaylists(playlist, index);
                else ReorderTracks((Track[])drag.Item, index);
            })) e.Effects = DragDropEffects.Move;
        }
        e.Handled = true;
    }

    private void Reorder_DragLeave(object sender, DragEventArgs e) => ClearInsertion();

    private void ClearInsertion()
    {
        if (insertionAdorner is { } adorner) {
            AdornerLayer.GetAdornerLayer(adorner.AdornedElement)?.Remove(adorner);
            insertionAdorner = null;
        }
    }

    internal void ReorderPlaylists(Playlist playlist, int insertion)
    {
        List<Playlist> ordered = Reordering.Move(Playlists, [playlist], insertion);
        List<Guid> previous = Settings.PlaylistOrder;
        Settings.PlaylistOrder = ordered.Select(p => p.Id).ToList();
        try {
            store.SaveSettings(Settings);
        }
        catch (Exception ex) when (ex is System.IO.IOException or UnauthorizedAccessException or InvalidOperationException) {
            Settings.PlaylistOrder = previous;
            throw;
        }
        Reordering.Apply(Playlists, ordered);
        Status = "Playlist order saved";
    }

    internal void ReorderTracks(IReadOnlyList<Track> moving, int insertion)
    {
        if (SelectedPlaylist is not { } playlist) return;
        List<Track> ordered = Reordering.Move(playlist.Tracks, moving, insertion);
        var candidate = new Playlist { Id = playlist.Id, Name = playlist.Name, Tracks = new(ordered) };
        store.Save(candidate);
        var selected = FileGrid.SelectedItems.Cast<Track>().ToArray();
        Track? primary = SelectedTrack;
        CollectionViewSource.GetDefaultView(FileGrid.ItemsSource).SortDescriptions.Clear();
        foreach (var column in FileGrid.Columns) column.SortDirection = null;
        Reordering.Apply(playlist.Tracks, ordered);
        playlist.Renumber();
        FileGrid.SelectedItems.Clear();
        foreach (Track track in selected.Where(playlist.Tracks.Contains)) FileGrid.SelectedItems.Add(track);
        if (primary is not null) FileGrid.SelectedItem = primary;
        Status = "File order saved";
    }

    private static T? FindVisualChild<T>(DependencyObject parent) where T : DependencyObject
    {
        for (int i = 0; i < VisualTreeHelper.GetChildrenCount(parent); i++) {
            DependencyObject child = VisualTreeHelper.GetChild(parent, i);
            if (child is T match) return match;
            if (FindVisualChild<T>(child) is { } descendant) return descendant;
        }
        return null;
    }

    private sealed class InsertionAdorner : Adorner
    {
        private readonly double y;
        private readonly Brush brush;

        internal InsertionAdorner(FrameworkElement owner, double y, Brush brush) : base(owner)
        {
            this.y = y;
            this.brush = brush;
            IsHitTestVisible = false;
        }

        protected override void OnRender(DrawingContext drawingContext)
        {
            drawingContext.DrawLine(new Pen(brush, 2), new Point(2, y), new Point(ActualWidth - 2, y));
        }
    }
}
