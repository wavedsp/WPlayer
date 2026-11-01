using System.Globalization;
using System.IO;
using System.Runtime.InteropServices;
using System.Text;
using System.Text.RegularExpressions;
using Microsoft.CSharp.RuntimeBinder;

namespace WPlayer;

public sealed class LyricLine(double? seconds, string text) : ObservableObject
{
    private bool isCurrent;
    public double? Seconds { get; } = seconds;
    public string Text { get; } = text;
    public bool IsCurrent { get => isCurrent; internal set => Set(ref isCurrent, value); }
}

public sealed record LyricsDocument(IReadOnlyList<LyricLine> Lines, string Source = "", string? Warning = null)
{
    public bool IsTimed => Lines.Any(l => l.Seconds.HasValue);

    public int FindLine(double seconds)
    {
        int low = 0, high = Lines.Count - 1, found = -1;
        while (low <= high) {
            int middle = low + (high - low) / 2;
            if (Lines[middle].Seconds is { } start && start <= seconds) {
                found = middle;
                low = middle + 1;
            }
            else high = middle - 1;
        }
        return found;
    }
}

public static class Lyrics
{
    private const int MaximumBytes = 2 * 1024 * 1024;
    private const int MaximumLines = 10000;
    private static readonly SemaphoreSlim Gate = new(1, 1);
    private static readonly Regex TimeTag = new(@"\[([0-9]{1,5}):([0-5][0-9])(?:[.:]([0-9]{1,3}))?\]",
        RegexOptions.CultureInvariant, TimeSpan.FromSeconds(1));
    private static readonly Regex MetadataTag = new(@"^\[(?:ar|al|ti|au|by|re|ve|length|offset):.*\]\s*$",
        RegexOptions.IgnoreCase | RegexOptions.CultureInvariant, TimeSpan.FromSeconds(1));
    private static readonly Regex WordTag = new(@"<[0-9]{1,5}:[0-5][0-9](?:[.:][0-9]{1,3})?>",
        RegexOptions.CultureInvariant, TimeSpan.FromSeconds(1));

    public static async Task<LyricsDocument> LoadAsync(string path, CancellationToken token = default)
    {
        token.ThrowIfCancellationRequested();
        if (!AudioFiles.IsSupported(path)) return new([]);
        await Gate.WaitAsync(token);
        try {
            var completion = new TaskCompletionSource<LyricsDocument>(TaskCreationOptions.RunContinuationsAsynchronously);
            var thread = new Thread(() => {
                try {
                    token.ThrowIfCancellationRequested();
                    string sidecar = Path.ChangeExtension(path, ".lrc");
                    LyricsDocument result;
                    try {
                        using var file = new FileStream(sidecar, FileMode.Open, FileAccess.Read, FileShare.ReadWrite | FileShare.Delete);
                        if (file.Length > MaximumBytes) throw new InvalidDataException("The lyrics file exceeds the 2 MiB limit.");
                        byte[] prefix = new byte[(int)Math.Min(3, file.Length)];
                        file.ReadExactly(prefix);
                        file.Position = 0;
                        Encoding encoding = prefix.Length >= 2 && prefix[0] == 255 && prefix[1] == 254
                            ? new UnicodeEncoding(false, true, true)
                            : prefix.Length >= 2 && prefix[0] == 254 && prefix[1] == 255
                                ? new UnicodeEncoding(true, true, true) : new UTF8Encoding(true, true);
                        using var reader = new StreamReader(file, encoding, detectEncodingFromByteOrderMarks: false);
                        char[] buffer = new char[MaximumBytes + 1];
                        int length = reader.ReadBlock(buffer, 0, buffer.Length);
                        if (length > MaximumBytes) throw new InvalidDataException("The lyrics file exceeds the text limit.");
                        result = Parse(new string(buffer, 0, length), sidecar);
                    }
                    catch (FileNotFoundException) {
                        result = new[] { ".mp3", ".wma" }.Contains(Path.GetExtension(path), StringComparer.OrdinalIgnoreCase)
                            ? Parse(TrackImporter.ReadShellLyrics(path), "Embedded lyrics") : new([]);
                    }
                    token.ThrowIfCancellationRequested();
                    completion.SetResult(result);
                }
                catch (OperationCanceledException) {
                    completion.SetCanceled(token);
                }
                catch (Exception ex) when (ex is IOException or InvalidDataException or UnauthorizedAccessException or COMException or
                    RuntimeBinderException or NotSupportedException or InvalidOperationException or DecoderFallbackException or RegexMatchTimeoutException) {
                    completion.SetResult(new([], Warning: $"Lyrics could not be loaded: {ex.Message}"));
                }
                catch (Exception ex) {
                    completion.SetException(ex);
                }
            }) { IsBackground = true, Name = "WPlayer lyrics" };
            thread.SetApartmentState(ApartmentState.STA);
            thread.Start();
            return await completion.Task;
        }
        finally {
            Gate.Release();
        }
    }

    public static LyricsDocument Parse(string text, string source = "")
    {
        if (text.Length > MaximumBytes) throw new InvalidDataException("The embedded lyrics exceed the text limit.");
        var timed = new List<LyricLine>();
        var plain = new List<LyricLine>();
        double offset = 0;
        foreach (string raw in text.Trim('\0', '\uFEFF').Replace("\r\n", "\n").Replace('\r', '\n').Split('\n')) {
            string line = raw.Trim();
            if (line.StartsWith("[offset:", StringComparison.OrdinalIgnoreCase) && line.EndsWith(']')) {
                if (!double.TryParse(line.AsSpan(8, line.Length - 9), NumberStyles.AllowLeadingSign,
                    CultureInfo.InvariantCulture, out double milliseconds) || !double.IsFinite(milliseconds)) {
                    throw new InvalidDataException("Invalid LRC timing offset.");
                }
                offset = milliseconds / 1000;
                continue;
            }
            MatchCollection tags = TimeTag.Matches(line);
            if (tags.Count > 0 && tags[0].Index == 0) {
                int end = 0;
                var times = new List<double>();
                foreach (Match tag in tags) {
                    if (tag.Index != end) break;
                    double start = int.Parse(tag.Groups[1].Value, CultureInfo.InvariantCulture) * 60 +
                        int.Parse(tag.Groups[2].Value, CultureInfo.InvariantCulture);
                    if (tag.Groups[3].Success) start += double.Parse("0." + tag.Groups[3].Value, CultureInfo.InvariantCulture);
                    times.Add(start);
                    end = tag.Index + tag.Length;
                }
                string words = WordTag.Replace(line[end..], "");
                foreach (double time in times) timed.Add(new LyricLine(time, words));
            }
            else if (!MetadataTag.IsMatch(line) && line.Length > 0) {
                if (line.StartsWith('[') && line.Length > 1 && char.IsAsciiDigit(line[1])) {
                    throw new InvalidDataException("Invalid LRC timestamp.");
                }
                plain.Add(new LyricLine(null, line));
            }
            if (timed.Count + plain.Count > MaximumLines) throw new InvalidDataException("The lyrics contain too many lines.");
        }
        if (timed.Count > 0) {
            return new(timed.Select(l => new LyricLine(Math.Max(0, l.Seconds!.Value - offset), l.Text))
                .OrderBy(l => l.Seconds).ToArray(), source);
        }
        return new(plain, source);
    }
}
