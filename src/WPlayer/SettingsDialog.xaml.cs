using System.IO;
using System.Windows;
using Microsoft.Win32;

namespace WPlayer;

public partial class SettingsDialog : Window
{
    public int SampleRate { get; private set; }
    public int Channels { get; private set; }
    public int Bits { get; private set; }
    public string WinsapPath => WinsapBox.Text.Trim().Trim('"');
    public AppTheme SelectedTheme => Enum.Parse<AppTheme>((string)ThemeBox.SelectedValue);
    public AccentScheme SelectedAccent => (AccentScheme)AccentBox.SelectedItem;

    public SettingsDialog(PlayerSettings settings)
    {
        InitializeComponent();
        RateBox.ItemsSource = new[] { 8000, 12000, 16000, 22050, 24000, 32000, 44100, 48000, 96000, 192000 };
        RateBox.Text = settings.RawSampleRate.ToString();
        ChannelBox.SelectedIndex = settings.RawChannels - 1;
        BitsBox.ItemsSource = new[] { 8, 16, 24, 32 };
        BitsBox.SelectedItem = settings.RawBitsPerSample;
        WinsapBox.Text = settings.WinsapPath;
        ThemeBox.SelectedValue = settings.Theme.ToString();
        AccentBox.ItemsSource = Enum.GetValues<AccentScheme>();
        AccentBox.SelectedItem = settings.Accent;
    }

    private void Browse_Click(object sender, RoutedEventArgs e)
    {
        var dialog = new OpenFileDialog { Filter = "WinSap executable (*.exe)|*.exe", Title = "Locate WinSap" };
        if (dialog.ShowDialog(this) == true) WinsapBox.Text = dialog.FileName;
    }

    private void Save_Click(object sender, RoutedEventArgs e)
    {
        if (!int.TryParse(RateBox.Text, out int rate) || rate is < 8000 or > 192000) {
            MessageBox.Show(this, "Enter a sample rate between 8000 and 192000 Hz.", "WPlayer");
            return;
        }
        if (WinsapPath.Length > 0 && (!File.Exists(WinsapPath) || !Path.GetExtension(WinsapPath).Equals(".exe", StringComparison.OrdinalIgnoreCase))) {
            MessageBox.Show(this, "Choose an existing WinSap .exe or leave the path blank.", "WPlayer");
            return;
        }
        SampleRate = rate;
        Channels = ChannelBox.SelectedIndex + 1;
        Bits = (int)BitsBox.SelectedItem;
        DialogResult = true;
    }
}
