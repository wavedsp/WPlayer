using System.Diagnostics;
using System.IO;

namespace WPlayer;

public static class WinsapLauncher
{
    public static string? FindExecutable(string configured)
    {
        if (File.Exists(configured)) return configured;
        var directories = new List<string> { AppContext.BaseDirectory, Environment.CurrentDirectory };
        DirectoryInfo? ancestor = new(AppContext.BaseDirectory);
        while (ancestor is not null) {
            directories.Add(Path.Combine(ancestor.FullName, "winsap"));
            ancestor = ancestor.Parent;
        }
        foreach (string directory in directories.Distinct(StringComparer.OrdinalIgnoreCase)) {
            foreach (string relative in new[] { "winsap.exe", @"bin\x64\Release\winsap.exe",
                @"bin\x64\Debug\winsap.exe", @"bin\x86\Release\winsap32.exe" }) {
                string candidate = Path.Combine(directory, relative);
                if (File.Exists(candidate)) return candidate;
            }
        }
        return null;
    }

    public static ProcessStartInfo CreateStartInfo(string executable, string filePath)
    {
        string originalPath = Path.GetFullPath(filePath);
        var start = new ProcessStartInfo(executable) {
            UseShellExecute = false,
            WorkingDirectory = Path.GetDirectoryName(originalPath)!
        };
        start.ArgumentList.Add(Path.GetFileName(originalPath));
        return start;
    }
}
