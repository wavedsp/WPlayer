using System.IO;
using System.Windows;
using System.Windows.Automation;
using System.Windows.Controls;
using System.Windows.Media;
using WPlayer;

internal static partial class Program
{
    private static async Task TestContextMenusAsync()
    {
        var store = new LibraryStore(Path.Combine(root, "Popup menu library"));
        store.SaveSettings(new PlayerSettings { Theme = AppTheme.Dark });
        store.Save(new Playlist { Name = "Popup menu test", Tracks = [new Track { FilePath = raw }] });
        var window = new MainWindow(store);
        window.Show();
        await Task.Delay(80);
        try {
            foreach (AppTheme theme in new[] { AppTheme.Dark, AppTheme.Light }) {
                Appearance.Apply(theme, AccentScheme.Purple);
                var fileMenu = window.FileGrid.ContextMenu;
                fileMenu.PlacementTarget = window.FileGrid;
                fileMenu.IsOpen = true;
                await Task.Delay(40);
                fileMenu.UpdateLayout();
                AssertPopupLayout(fileMenu, theme);
                fileMenu.IsOpen = false;
                var options = Descendants<Button>(window).Single(button =>
                    AutomationProperties.GetName(button) == "Playlist options");
                Click(options);
                await Task.Delay(40);
                options.ContextMenu.UpdateLayout();
                AssertPopupLayout(options.ContextMenu, theme);
                options.ContextMenu.IsOpen = false;
            }
        }
        finally {
            window.FileGrid.ContextMenu.IsOpen = false;
            foreach (Button button in Descendants<Button>(window)) {
                if (button.ContextMenu is { } menu) menu.IsOpen = false;
            }
            window.Close();
        }
        Console.WriteLine("File and playlist popup menus follow both palettes without a gutter overlapping their labels.");
    }

    private static void AssertPopupLayout(ContextMenu menu, AppTheme theme)
    {
        var resources = Application.Current.Resources;
        Check(menu.IsOpen && menu.ActualWidth > 100 && menu.ActualHeight > 40, "Popup opens and completes layout");
        Check(menu.Template.FindName("PopupChrome", menu) is Border chrome &&
            ((SolidColorBrush)chrome.Background).Color == ((SolidColorBrush)resources["Surface"]).Color,
            $"{theme} popup uses app-controlled chrome without the default icon-gutter overlay");
        foreach (MenuItem item in menu.Items.OfType<MenuItem>()) {
            var header = Descendants<ContentPresenter>(item).First(p => Equals(p.Content, item.Header));
            Rect bounds = new(header.TranslatePoint(new Point(), menu), header.RenderSize);
            Check(bounds.Left >= 4 && bounds.Right <= menu.ActualWidth - 2 && header.ActualHeight > 0,
                "Menu label is fully inside the popup: " + item.Header);
            Check(((SolidColorBrush)item.Foreground).Color == ((SolidColorBrush)resources["Text"]).Color,
                "Menu label follows the current palette: " + item.Header);
        }
    }
}
