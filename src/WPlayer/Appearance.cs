using System.Diagnostics;
using System.Security;
using System.Windows;
using System.Windows.Media;
using Microsoft.Win32;

namespace WPlayer;

public static class Appearance
{
    private static AppTheme theme;
    private static AccentScheme accent;
    private static bool listening;

    public static bool IsDark { get; private set; }

    public static void Apply(AppTheme selectedTheme, AccentScheme selectedAccent)
    {
        if (!Enum.IsDefined(selectedTheme)) throw new ArgumentOutOfRangeException(nameof(selectedTheme));
        if (!Enum.IsDefined(selectedAccent)) throw new ArgumentOutOfRangeException(nameof(selectedAccent));
        if (listening && theme == selectedTheme && accent == selectedAccent) return;
        bool themeChanged = !listening || theme != selectedTheme;
        theme = selectedTheme;
        accent = selectedAccent;
        if (!listening) {
            SystemEvents.UserPreferenceChanged += SystemPreferenceChanged;
            Application.Current.Exit += (_, _) => Shutdown();
            listening = true;
        }
        // WPF's built-in Fluent theme covers controls and window chrome, but its code API is experimental.
#pragma warning disable WPF0001
        if (themeChanged) {
            Application.Current.ThemeMode = theme switch {
                AppTheme.Light => ThemeMode.Light,
                AppTheme.Dark => ThemeMode.Dark,
                _ => ThemeMode.System
            };
        }
#pragma warning restore WPF0001
        RefreshSystemTheme();
    }

    internal static bool ResolveDark(AppTheme selectedTheme, bool systemDark) =>
        selectedTheme == AppTheme.Dark || selectedTheme == AppTheme.System && systemDark;

    internal static void RefreshSystemTheme()
    {
        bool systemDark = false;
        if (theme == AppTheme.System) {
            try {
                using var key = Registry.CurrentUser.OpenSubKey(@"Software\Microsoft\Windows\CurrentVersion\Themes\Personalize");
                systemDark = key?.GetValue("AppsUseLightTheme") is int value && value == 0;
            }
            catch (Exception ex) when (ex is SecurityException or UnauthorizedAccessException) {
                Trace.TraceWarning("Cannot read the Windows app theme; using the light palette: {0}", ex.Message);
            }
        }
        IsDark = ResolveDark(theme, systemDark);
        var resources = Application.Current.Resources;
        void Brush(string name, string color)
        {
            var brush = new SolidColorBrush((Color)ColorConverter.ConvertFromString(color));
            brush.Freeze();
            resources[name] = brush;
        }
        Brush("WindowBackground", IsDark ? "#191D24" : "#F3F4F6");
        Brush("Surface", IsDark ? "#222730" : "#FFFFFF");
        Brush("HeaderBackground", IsDark ? "#2A303B" : "#F5F6F8");
        Brush("ControlHover", IsDark ? "#363E4B" : "#E9EDF3");
        Brush("PanelBorder", IsDark ? "#444D5B" : "#D5D9DF");
        Brush("GridLine", IsDark ? "#333B47" : "#EEF0F3");
        Brush("Text", IsDark ? "#F0F3F8" : "#202A36");
        Brush("Muted", IsDark ? "#B5BFCE" : "#586575");
        Brush("Error", IsDark ? "#FFABA3" : "#AE2B20");
        var colors = accent switch {
            AccentScheme.Blue => ("#2563EB", "#1D4ED8", "#1E40AF", "#DBEAFE", "#223B62", "#8DB9FF"),
            AccentScheme.Green => ("#157347", "#11623C", "#0D5031", "#DCF3E4", "#203E31", "#7ED7A5"),
            AccentScheme.Red => ("#C43B3B", "#AE3030", "#932727", "#FCE2E2", "#542D34", "#FFAAAA"),
            AccentScheme.Purple => ("#7B3FB7", "#69339F", "#582989", "#EEE1FA", "#413051", "#D4ABFF"),
            AccentScheme.Grey => ("#586575", "#485463", "#394553", "#E3E8EE", "#3B4552", "#CED7E3"),
            _ => throw new ArgumentOutOfRangeException(nameof(accent))
        };
        Brush("Accent", colors.Item1);
        Brush("AccentHover", colors.Item2);
        Brush("AccentPressed", colors.Item3);
        Brush("Selection", IsDark ? colors.Item5 : colors.Item4);
        Brush("AccentText", IsDark ? colors.Item6 : colors.Item1);
        resources[SystemColors.HighlightBrushKey] = resources["Selection"];
        resources[SystemColors.HighlightTextBrushKey] = resources["Text"];
        resources[SystemColors.InactiveSelectionHighlightBrushKey] = resources["Selection"];
        resources[SystemColors.InactiveSelectionHighlightTextBrushKey] = resources["Text"];
        resources[SystemColors.AccentColorBrushKey] = resources["Accent"];
    }

    private static void SystemPreferenceChanged(object sender, UserPreferenceChangedEventArgs e)
    {
        if (theme != AppTheme.System || Application.Current.Dispatcher.HasShutdownStarted) return;
        Application.Current.Dispatcher.BeginInvoke(() => {
            if (theme == AppTheme.System) RefreshSystemTheme();
        });
    }

    internal static void Shutdown()
    {
        if (!listening) return;
        SystemEvents.UserPreferenceChanged -= SystemPreferenceChanged;
        listening = false;
    }
}
