using System.IO;
using System.Net;
using System.Net.Http;
using System.Text;
using System.Text.Json;
using System.Text.RegularExpressions;

namespace WPlayer;

internal sealed record SongQuery(string Title, string Artist, string Album, double Duration)
{
    internal static SongQuery FromTrack(Track track)
    {
        string title = track.Title.Trim();
        string artist = track.Artist.Trim();
        if (title.Length == 0) {
            title = Regex.Replace(Path.GetFileNameWithoutExtension(track.FilePath), @"^\s*(?:\d{1,3}\s*[._-]\s*|0\d{1,2}\s+)", "");
            string[] parts = title.Split(" - ", 2, StringSplitOptions.TrimEntries);
            if (artist.Length == 0 && parts.Length == 2) { artist = parts[0]; title = parts[1]; }
        }
        return new(title, artist, track.Album.Trim(), track.DurationSeconds);
    }
}

internal sealed record SongCandidate(long Id, string Title, string Artist, string Album, double Duration,
    string SyncedLyrics = "", string PlainLyrics = "", bool Instrumental = false)
{
    public string Description => $"{Title}  /  {Artist}  /  {Album}  /  {TimeText.Format(Duration)}" +
        (SyncedLyrics.Length > 0 ? "  [timed lyrics]" : PlainLyrics.Length > 0 ? "  [plain lyrics]" : "  [no lyrics]");
    internal string LyricsText => SyncedLyrics.Length > 0 ? SyncedLyrics : PlainLyrics;
}

internal sealed record SongMatch(SongCandidate Song, double Score)
{
    public string Description => $"{Score:P0} match score  |  {Song.Description}";
}

internal interface ISongLookup
{
    Task<IReadOnlyList<SongMatch>> SearchAsync(SongQuery query, CancellationToken token);
    Task<byte[]?> GetCoverAsync(SongCandidate song, CancellationToken token);
}

internal static class SongMatching
{
    internal static string Normalize(string value) => string.Concat(value.Normalize(NormalizationForm.FormKC)
        .EnumerateRunes().Where(Rune.IsLetterOrDigit).Select(rune => Rune.ToLowerInvariant(rune).ToString()));

    private static string Artists(string value) => string.Join("|", Regex.Split(value, @"[、&;/,，；|]+")
        .Select(Normalize).Where(s => s.Length > 0).Order(StringComparer.Ordinal));

    private static double Similarity(string left, string right)
    {
        left = Normalize(left); right = Normalize(right);
        if (left == right) return 1;
        if (left.Length == 0 || right.Length == 0) return 0;
        int[] row = Enumerable.Range(0, right.Length + 1).ToArray();
        for (int i = 1; i <= left.Length; i++) {
            int previous = row[0]; row[0] = i;
            for (int j = 1; j <= right.Length; j++) {
                int old = row[j];
                row[j] = Math.Min(Math.Min(row[j] + 1, row[j - 1] + 1),
                    previous + (left[i - 1] == right[j - 1] ? 0 : 1));
                previous = old;
            }
        }
        return 1 - row[^1] / (double)Math.Max(left.Length, right.Length);
    }

    internal static IReadOnlyList<SongMatch> Rank(SongQuery query, IEnumerable<SongCandidate> candidates) =>
        candidates.Select(song => {
            double weight = 0.65, score = 0.65 * Similarity(query.Title, song.Title);
            if (query.Artist.Length > 0) { weight += 0.2; score += 0.2 * Similarity(Artists(query.Artist), Artists(song.Artist)); }
            if (query.Album.Length > 0) { weight += 0.05; score += 0.05 * Similarity(query.Album, song.Album); }
            if (query.Duration > 0 && song.Duration > 0) {
                weight += 0.1;
                score += 0.1 * Math.Max(0, 1 - Math.Abs(query.Duration - song.Duration) / 10);
            }
            return new SongMatch(song, score / weight);
        }).OrderByDescending(match => match.Score).ThenByDescending(match => match.Song.SyncedLyrics.Length > 0).ToArray();

    internal static SongCandidate? Automatic(SongQuery query, IReadOnlyList<SongMatch> matches)
    {
        if (query.Artist.Length == 0 || query.Duration <= 0 || Normalize(query.Title).Length < 2) return null;
        var plausible = matches.Where(match => Normalize(match.Song.Title) == Normalize(query.Title) &&
            Artists(match.Song.Artist) == Artists(query.Artist) && match.Song.Duration > 0 &&
            Math.Abs(query.Duration - match.Song.Duration) <= 3 &&
            (query.Album.Length == 0 || Normalize(query.Album) == Normalize(match.Song.Album)))
            .GroupBy(match => Normalize(match.Song.Album)).ToArray();
        return plausible.Length == 1 ? plausible[0].OrderBy(match => Math.Abs(query.Duration - match.Song.Duration))
            .ThenByDescending(match => match.Song.SyncedLyrics.Length > 0).First().Song : null;
    }
}

internal sealed class OnlineSongLookup : ISongLookup
{
    private static readonly HttpClient SharedClient = new(new HttpClientHandler {
        AllowAutoRedirect = false, AutomaticDecompression = DecompressionMethods.All
    }) { Timeout = TimeSpan.FromSeconds(20) };
    private static readonly SemaphoreSlim MusicBrainzGate = new(1, 1);
    private static long nextMusicBrainzRequest;
    private readonly HttpClient client;

    internal OnlineSongLookup(HttpClient? client = null) => this.client = client ?? SharedClient;

    public async Task<IReadOnlyList<SongMatch>> SearchAsync(SongQuery query, CancellationToken token)
    {
        if (string.IsNullOrWhiteSpace(query.Title) || new[] { query.Title, query.Artist, query.Album }.Any(s => s.Length > 256)) {
            throw new InvalidOperationException("Enter a song title; search fields must be at most 256 characters.");
        }
        string url = "https://lrclib.net/api/search?track_name=" + Uri.EscapeDataString(query.Title);
        if (query.Artist.Length > 0) url += "&artist_name=" + Uri.EscapeDataString(query.Artist);
        if (query.Album.Length > 0) url += "&album_name=" + Uri.EscapeDataString(query.Album);
        byte[]? bytes = await ReadAsync(new(url), 6 * 1024 * 1024, false, token);
        using JsonDocument document = JsonDocument.Parse(bytes!, new() { MaxDepth = 32 });
        if (document.RootElement.ValueKind != JsonValueKind.Array) throw new InvalidDataException("LRCLIB returned an invalid search response.");
        var songs = new List<SongCandidate>();
        foreach (JsonElement item in document.RootElement.EnumerateArray().Take(50)) {
            if (item.ValueKind != JsonValueKind.Object) throw new InvalidDataException("LRCLIB returned an invalid candidate.");
            string title = Text(item, "trackName"), artist = Text(item, "artistName"), album = Text(item, "albumName");
            string synced = Text(item, "syncedLyrics"), plain = Text(item, "plainLyrics");
            if (title.Length == 0 || title.Length > 256 || artist.Length > 256 || album.Length > 256 ||
                Encoding.UTF8.GetByteCount(synced) > 2 * 1024 * 1024 || Encoding.UTF8.GetByteCount(plain) > 2 * 1024 * 1024 ||
                !item.TryGetProperty("id", out var id) || !id.TryGetInt64(out long number) || number <= 0) continue;
            double duration = item.TryGetProperty("duration", out var time) && time.TryGetDouble(out double value) &&
                double.IsFinite(value) && value >= 0 ? value : 0;
            bool instrumental = item.TryGetProperty("instrumental", out var flag) && flag.ValueKind == JsonValueKind.True;
            songs.Add(new(number, title, artist, album, duration, synced, plain, instrumental));
        }
        if (document.RootElement.GetArrayLength() > 0 && songs.Count == 0) throw new InvalidDataException("LRCLIB returned no valid candidates.");
        return SongMatching.Rank(query, songs.DistinctBy(song => song.Id));
    }

    public async Task<byte[]?> GetCoverAsync(SongCandidate song, CancellationToken token)
    {
        if (song.Artist.Length == 0 || song.Album.Length == 0) return null;
        static string Quote(string value) => "\"" + value.Replace("\\", "\\\\").Replace("\"", "\\\"") + "\"";
        string query = $"release:{Quote(song.Album)} AND artist:{Quote(song.Artist)}";
        byte[]? bytes;
        await MusicBrainzGate.WaitAsync(token);
        try {
            long delay = nextMusicBrainzRequest - Environment.TickCount64;
            if (delay > 0) await Task.Delay(TimeSpan.FromMilliseconds(delay), token);
            bytes = await ReadAsync(new("https://musicbrainz.org/ws/2/release/?fmt=json&limit=5&query=" +
                Uri.EscapeDataString(query)), 1024 * 1024, false, token);
        }
        finally {
            nextMusicBrainzRequest = Environment.TickCount64 + 1100;
            MusicBrainzGate.Release();
        }
        using JsonDocument document = JsonDocument.Parse(bytes!, new() { MaxDepth = 32 });
        if (!document.RootElement.TryGetProperty("releases", out var releases) || releases.ValueKind != JsonValueKind.Array) {
            throw new InvalidDataException("MusicBrainz returned an invalid release response.");
        }
        foreach (JsonElement release in releases.EnumerateArray()) {
            if (SongMatching.Normalize(Text(release, "title")) != SongMatching.Normalize(song.Album) ||
                !Guid.TryParse(Text(release, "id"), out Guid id) ||
                !release.TryGetProperty("artist-credit", out var credits) || credits.ValueKind != JsonValueKind.Array) continue;
            string artist = string.Join("; ", credits.EnumerateArray().Select(credit => Text(credit, "name")));
            if (SongMatching.Normalize(artist) != SongMatching.Normalize(song.Artist)) continue;
            byte[]? image = await ReadAsync(new($"https://coverartarchive.org/release/{id}/front-250"),
                8 * 1024 * 1024, true, token);
            if (image is not null) { AudioFileEditor.ValidateArtwork(image); return image; }
        }
        return null;
    }

    private async Task<byte[]?> ReadAsync(Uri uri, int maximum, bool artwork, CancellationToken token)
    {
        using var timeout = CancellationTokenSource.CreateLinkedTokenSource(token);
        timeout.CancelAfter(TimeSpan.FromSeconds(20));
        token = timeout.Token;
        int redirects = 0, retries = 0;
        while (true) {
            if (!Allowed(uri, artwork)) throw new IOException("The online service returned an untrusted download location.");
            using var request = new HttpRequestMessage(HttpMethod.Get, uri);
            request.Headers.UserAgent.ParseAdd("WPlayer/1.0 (Windows; opt-in song metadata lookup)");
            using HttpResponseMessage response = await client.SendAsync(request, HttpCompletionOption.ResponseHeadersRead, token);
            if ((int)response.StatusCode is 301 or 302 or 303 or 307 or 308) {
                if (++redirects > 5) throw new IOException("The online service returned too many redirects.");
                uri = response.Headers.Location is { } location ? new Uri(uri, location) :
                    throw new IOException("The service returned a redirect without a destination.");
                continue;
            }
            if (response.StatusCode is HttpStatusCode.TooManyRequests or HttpStatusCode.ServiceUnavailable && retries < 2) {
                TimeSpan requested = response.Headers.RetryAfter?.Delta ??
                    (response.Headers.RetryAfter?.Date - DateTimeOffset.UtcNow) ?? TimeSpan.Zero;
                TimeSpan delay = TimeSpan.FromMilliseconds(1100 * (++retries));
                if (requested > delay) delay = requested;
                if (delay > TimeSpan.FromSeconds(8)) response.EnsureSuccessStatusCode();
                await Task.Delay(delay, token);
                continue;
            }
            if (artwork && response.StatusCode == HttpStatusCode.NotFound) return null;
            response.EnsureSuccessStatusCode();
            if (response.Content.Headers.ContentLength > maximum) throw new IOException("The online response exceeds the download size limit.");
            await using Stream input = await response.Content.ReadAsStreamAsync(token);
            using var output = new MemoryStream();
            byte[] buffer = new byte[16384];
            int length;
            while ((length = await input.ReadAsync(buffer, token)) > 0) {
                if (output.Length + length > maximum) throw new IOException("The online response exceeds the download size limit.");
                output.Write(buffer, 0, length);
            }
            return output.ToArray();
        }
    }

    private static bool Allowed(Uri uri, bool artwork) => uri.Scheme == Uri.UriSchemeHttps && uri.IsDefaultPort &&
        uri.UserInfo.Length == 0 && (uri.Host is "lrclib.net" or "www.lrclib.net" or "musicbrainz.org" ||
        artwork && (uri.Host == "coverartarchive.org" || uri.Host == "archive.org" || uri.Host.EndsWith(".archive.org", StringComparison.OrdinalIgnoreCase)));

    private static string Text(JsonElement item, string name) =>
        item.TryGetProperty(name, out var value) && value.ValueKind == JsonValueKind.String ? value.GetString() ?? "" : "";
}
