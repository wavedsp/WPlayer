using System.Windows;
using System.Windows.Controls;

namespace WPlayer;

public sealed class NameDialog : Window
{
    private readonly TextBox nameBox;
    public string Value => nameBox.Text.Trim();

    public NameDialog(string current)
    {
        Title = "Rename playlist";
        Width = 420;
        SizeToContent = SizeToContent.Height;
        ResizeMode = ResizeMode.NoResize;
        WindowStartupLocation = WindowStartupLocation.CenterOwner;
        ShowInTaskbar = false;
        var panel = new StackPanel { Margin = new Thickness(20) };
        panel.Children.Add(new TextBlock { Text = "Playlist name", Margin = new Thickness(0, 0, 0, 8) });
        nameBox = new TextBox { Text = current, MaxLength = 120 };
        System.Windows.Automation.AutomationProperties.SetName(nameBox, "Playlist name");
        panel.Children.Add(nameBox);
        var buttons = new StackPanel { Orientation = Orientation.Horizontal, HorizontalAlignment = HorizontalAlignment.Right, Margin = new Thickness(0, 15, 0, 0) };
        buttons.Children.Add(new Button { Content = "Cancel", IsCancel = true, MinWidth = 85 });
        var save = new Button { Content = "Rename", IsDefault = true, MinWidth = 85 };
        save.Click += (_, _) => {
            if (Value.Length > 0) DialogResult = true; else nameBox.Focus();
        };
        buttons.Children.Add(save);
        panel.Children.Add(buttons);
        Content = panel;
        Loaded += (_, _) => { nameBox.Focus(); nameBox.SelectAll(); };
    }
}
