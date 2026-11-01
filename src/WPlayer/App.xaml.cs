using System.IO;
using System.Windows;

namespace WPlayer;

public partial class App : Application
{
    private SingleInstance? instance;
    internal bool StartMainWindow { get; init; } = true;
    protected override void OnStartup(StartupEventArgs e)
    {
        base.OnStartup(e);
        if (!StartMainWindow) return;
        try {
            instance = new SingleInstance();
            if (!instance.IsPrimary) {
                instance.ActivateExisting();
                Shutdown();
                return;
            }
            instance.Listen(() => Dispatcher.BeginInvoke(() => {
                if (MainWindow is not { IsVisible: true } existing) return;
                if (existing.WindowState == WindowState.Minimized) existing.WindowState = WindowState.Normal;
                existing.Activate();
            }));
            var store = new LibraryStore(Path.Combine(
                Environment.GetFolderPath(Environment.SpecialFolder.UserProfile), ".wplayer"));
            var window = new MainWindow(store);
            MainWindow = window;
            window.Show();
        }
        catch (Exception ex) when (ex is IOException or UnauthorizedAccessException or InvalidDataException) {
            MessageBox.Show($"WPlayer could not open its library.\n\n{ex.Message}",
                "WPlayer", MessageBoxButton.OK, MessageBoxImage.Error);
            Shutdown(1);
        }
    }

    protected override void OnExit(ExitEventArgs e)
    {
        instance?.Dispose();
        base.OnExit(e);
    }
}
