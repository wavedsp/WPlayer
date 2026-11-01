using System.Windows;
using System.Windows.Controls;
using System.Windows.Media;
using System.Windows.Media.Imaging;

namespace WPlayer;

public sealed class AboutDialog : Window
{
    public AboutDialog(string library, ImageSource icon)
    {
        Title = "About WPlayer";
        Icon = icon;
        Width = 570;
        SizeToContent = SizeToContent.Height;
        ResizeMode = ResizeMode.NoResize;
        WindowStartupLocation = WindowStartupLocation.CenterOwner;
        ShowInTaskbar = false;
        SetResourceReference(StyleProperty, typeof(Window));
        var panel = new DockPanel { Margin = new Thickness(20) };
        var close = new Button {
            Content = "OK", IsDefault = true, IsCancel = true, MinWidth = 85,
            HorizontalAlignment = HorizontalAlignment.Right, Margin = new Thickness(0, 18, 0, 0)
        };
        close.Click += (_, _) => DialogResult = true;
        DockPanel.SetDock(close, Dock.Bottom);
        panel.Children.Add(close);
        var image = new Image {
            Source = BitmapDecoder.Create(new Uri("pack://application:,,,/wplayer;component/wplayer.ico"),
                BitmapCreateOptions.PreservePixelFormat, BitmapCacheOption.OnLoad).Frames.Single(f => f.PixelWidth == 64),
            Width = 64, Height = 64, VerticalAlignment = VerticalAlignment.Top, Margin = new Thickness(0, 0, 18, 0)
        };
        System.Windows.Automation.AutomationProperties.SetName(image, "WPlayer icon");
        DockPanel.SetDock(image, Dock.Left);
        panel.Children.Add(image);
        var text = new StackPanel();
        var version = typeof(AboutDialog).Assembly.GetName().Version
            ?? throw new InvalidOperationException("WPlayer assembly version is missing.");
        text.Children.Add(new TextBlock { Text = $"WPlayer {version.ToString(3)}", FontSize = 22, FontWeight = FontWeights.SemiBold });
        text.Children.Add(new TextBlock { Text = "Playlist-focused audio listening", Margin = new Thickness(0, 3, 0, 16) });
        text.Children.Add(new TextBlock {
            Text = "Double-click a file to play. Space: play/pause.\nCtrl+N: new playlist. Ctrl+O: add files.\n" +
                "Ctrl+Left/Right: previous/next track. Delete: remove selected files.\n\n" +
                "One file only plays once and stops. In order stops after the last file.\n" +
                "Shuffle visits each file once per cycle; Random can repeat before every file has played.\n" +
                "List loop repeats the list; One file loop repeats the current track.",
            TextWrapping = TextWrapping.Wrap
        });
        text.Children.Add(new TextBlock { Text = $"Library: {library}", TextWrapping = TextWrapping.Wrap, Margin = new Thickness(0, 16, 0, 0) });
        panel.Children.Add(text);
        Content = panel;
    }
}
