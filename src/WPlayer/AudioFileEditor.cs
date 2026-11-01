using System.IO;
using System.Text.Json;
using System.Text;
using System.Windows.Media.Imaging;

namespace WPlayer;

internal sealed record MetadataEdit(string? FileName = null, string? Title = null,
    string? Artist = null, string? Album = null, string? Lyrics = null,
    byte[]? Artwork = null, bool ReplaceLyrics = false, bool ReplaceArtwork = false)
{
    internal bool HasTags => Title is not null || Artist is not null || Album is not null || Artwork is not null;
}

internal sealed record EditedFile(string OriginalPath, string FilePath, long Size);
internal sealed record FileEditResult(IReadOnlyList<EditedFile> Files, IReadOnlyList<string> Warnings);

internal static class AudioFileEditor
{
    internal static async Task<FileEditResult> ApplyAsync(IEnumerable<string> paths, MetadataEdit edit,
        Func<IReadOnlyList<EditedFile>, Task> saveReferences, CancellationToken token = default)
    {
        Entry[] entries = Plan(paths, edit);
        try {
            await Task.Run(() => {
                foreach (Entry entry in entries) {
                    token.ThrowIfCancellationRequested();
                    entry.Stage(edit);
                }
                token.ThrowIfCancellationRequested();
                foreach (Entry entry in entries) entry.CheckUnchanged();
                foreach (Entry entry in entries) entry.Commit();
            }, token);
            var files = entries.Select(entry => new EditedFile(entry.Source, entry.Target,
                new FileInfo(entry.Target).Length)).ToArray();
            await saveReferences(files);
            return new(files, await Task.Run(() => Cleanup(entries, committed: true)));
        }
        catch (Exception failure) when (IsEditError(failure)) {
            var errors = await Task.Run(() => {
                var messages = new List<string>();
                foreach (Entry entry in entries.Reverse()) {
                    try { entry.Rollback(); }
                    catch (Exception ex) when (IsEditError(ex)) {
                        messages.Add($"Could not restore {entry.Source}: {ex.Message}. " +
                            $"Keep recovery backups, if present: {entry.Backup}" +
                            (entry.LyricsBackup is null ? "" : $"; {entry.LyricsBackup}"));
                    }
                }
                messages.AddRange(Cleanup(entries, committed: false));
                return messages;
            });
            if (errors.Count > 0) {
                throw new IOException($"Editing failed: {failure.Message}\n\n" + string.Join("\n", errors), failure);
            }
            if (failure is OperationCanceledException) throw;
            throw new IOException($"No file edits were kept. {failure.Message}", failure);
        }
    }

    private static Entry[] Plan(IEnumerable<string> paths, MetadataEdit edit)
    {
        string[] sources = paths.Select(Path.GetFullPath).Distinct(StringComparer.OrdinalIgnoreCase).ToArray();
        if (sources.Length == 0 || edit is { FileName: null, Title: null, Artist: null, Album: null, Lyrics: null, Artwork: null }) {
            throw new InvalidOperationException("Select files and at least one field to change.");
        }
        if (sources.Length > 1 && (edit.FileName is not null || edit.Title is not null)) {
            throw new InvalidOperationException("File name and Title can only be edited for a single file.");
        }
        if (sources.Length > 1 && (edit.Lyrics is not null || edit.Artwork is not null)) {
            throw new InvalidOperationException("Downloaded lyrics and artwork must be applied to one file at a time.");
        }
        if (edit.Lyrics is { } lyrics) {
            if (string.IsNullOrWhiteSpace(lyrics) || Encoding.UTF8.GetByteCount(lyrics) > 2 * 1024 * 1024) {
                throw new InvalidDataException("Lyrics must be nonempty and no larger than 2 MiB.");
            }
            WPlayer.Lyrics.Parse(lyrics);
        }
        if (edit.Artwork is not null) ValidateArtwork(edit.Artwork);
        if (edit.FileName is { } name && (string.IsNullOrWhiteSpace(name) || name != name.Trim() ||
            name.IndexOfAny(Path.GetInvalidFileNameChars()) >= 0 || name.EndsWith('.') ||
            name.Split('.')[0].ToUpperInvariant() is "CON" or "PRN" or "AUX" or "NUL" ||
            IsNumberedDevice(name, "COM") || IsNumberedDevice(name, "LPT"))) {
            throw new InvalidOperationException("Enter a valid file name without its extension or folder path.");
        }
        var entries = new List<Entry>();
        foreach (string source in sources) {
            if (!AudioFiles.IsSupported(source)) throw new NotSupportedException($"Unsupported audio file: {source}");
            if (edit.HasTags && AudioFiles.IsRaw(source)) {
                throw new NotSupportedException("RAW/PCM files have no embedded Title, Artist or Album tags. Only their file name can be edited.");
            }
            if ((File.GetAttributes(source) & FileAttributes.ReadOnly) != 0) {
                throw new UnauthorizedAccessException($"The file is read-only: {source}");
            }
            string target = edit.FileName is null ? source :
                Path.Combine(Path.GetDirectoryName(source)!, edit.FileName + Path.GetExtension(source));
            if (!string.Equals(source, target, StringComparison.OrdinalIgnoreCase) &&
                (File.Exists(target) || Directory.Exists(target))) {
                throw new IOException($"The name is already in use. No files were changed:\n{target}");
            }
            var entry = new Entry(source, target);
            if (edit.Lyrics is not null) {
                entry.LyricsText = edit.Lyrics;
                entry.LyricsTarget = Path.ChangeExtension(target, ".lrc");
                if (File.Exists(entry.LyricsTarget) && !edit.ReplaceLyrics) {
                    throw new IOException("Lyrics already exist. Select explicit replacement to overwrite the .lrc file.");
                }
            }
            else if (edit.FileName is not null &&
                !string.Equals(Path.ChangeExtension(source, ".lrc"), Path.ChangeExtension(target, ".lrc"),
                    StringComparison.OrdinalIgnoreCase) && File.Exists(Path.ChangeExtension(source, ".lrc"))) {
                entry.LyricsSource = Path.ChangeExtension(source, ".lrc");
                entry.LyricsTarget = Path.ChangeExtension(target, ".lrc");
                if (File.Exists(entry.LyricsTarget) || Directory.Exists(entry.LyricsTarget)) {
                    throw new IOException($"A lyrics file already uses the new name. No files were changed:\n{entry.LyricsTarget}");
                }
            }
            entry.PrepareLyrics();
            entries.Add(entry);
        }
        return entries.ToArray();
    }

    internal static void ValidateArtwork(byte[] bytes)
    {
        if (bytes.Length == 0 || bytes.Length > 8 * 1024 * 1024) throw new InvalidDataException("Artwork exceeds the 8 MiB limit or is empty.");
        using var stream = new MemoryStream(bytes, writable: false);
        BitmapDecoder decoder = BitmapDecoder.Create(stream, BitmapCreateOptions.DelayCreation, BitmapCacheOption.None);
        if (decoder is not JpegBitmapDecoder and not PngBitmapDecoder || decoder.Frames.Count != 1 ||
            decoder.Frames[0].PixelWidth > 4096 || decoder.Frames[0].PixelHeight > 4096) {
            throw new InvalidDataException("Artwork must be a single JPEG or PNG image, at most 4096 by 4096 pixels.");
        }
        BitmapFrame frame = decoder.Frames[0];
        int stride = checked((frame.PixelWidth * frame.Format.BitsPerPixel + 7) / 8);
        frame.CopyPixels(new byte[checked(stride * frame.PixelHeight)], stride, 0);
    }

    private static bool IsNumberedDevice(string name, string prefix)
    {
        string stem = name.Split('.')[0];
        return stem.Length == 4 && stem.StartsWith(prefix, StringComparison.OrdinalIgnoreCase) &&
            stem[3] is >= '1' and <= '9';
    }

    private static bool IsEditError(Exception ex) => ex is IOException or InvalidDataException or UnauthorizedAccessException or
        InvalidOperationException or NotSupportedException or ArgumentException or OperationCanceledException or
        TagLib.CorruptFileException or TagLib.UnsupportedFormatException or JsonException;

    private static List<string> Cleanup(IEnumerable<Entry> entries, bool committed)
    {
        var warnings = new List<string>();
        foreach (Entry entry in entries) {
            foreach (string path in new[] { entry.Staged ? entry.Temporary : null,
                committed || !entry.Replaced ? entry.Backup : null,
                entry.LyricsTemporary, committed || !entry.LyricsReplaced ? entry.LyricsBackup : null }.OfType<string>()) {
                try { File.Delete(path); }
                catch (Exception ex) when (ex is IOException or UnauthorizedAccessException) {
                    warnings.Add($"Could not remove temporary file {path}: {ex.Message}");
                }
            }
        }
        return warnings;
    }

    private sealed class Entry
    {
        internal string Source { get; }
        internal string Target { get; }
        internal string Temporary { get; }
        internal string Backup { get; }
        internal string? LyricsSource { get; set; }
        internal string? LyricsTarget { get; set; }
        internal string? LyricsText { get; set; }
        internal string? LyricsTemporary { get; private set; }
        internal string? LyricsBackup { get; private set; }
        internal bool LyricsReplaced { get; private set; }
        internal bool Staged { get; private set; }
        internal bool Replaced { get; private set; }
        private bool renamed;
        private bool copiedLyrics;
        private bool lyricsExisted;
        private long lyricsLength;
        private DateTime lyricsWriteTime;
        private readonly long originalLength;
        private readonly DateTime originalWriteTime;

        internal Entry(string source, string target)
        {
            Source = source;
            Target = target;
            Temporary = Path.Combine(Path.GetDirectoryName(source)!, $".wplayer-{Guid.NewGuid():N}{Path.GetExtension(source)}");
            Backup = source + $".wplayer-{Guid.NewGuid():N}.bak";
            var info = new FileInfo(source);
            originalLength = info.Length;
            originalWriteTime = info.LastWriteTimeUtc;
        }

        internal void PrepareLyrics()
        {
            if (LyricsTarget is null) return;
            LyricsTemporary = LyricsTarget + $".wplayer-{Guid.NewGuid():N}.tmp";
            LyricsBackup = LyricsTarget + $".wplayer-{Guid.NewGuid():N}.bak";
            lyricsExisted = File.Exists(LyricsTarget);
            if (lyricsExisted) {
                var info = new FileInfo(LyricsTarget);
                lyricsLength = info.Length;
                lyricsWriteTime = info.LastWriteTimeUtc;
            }
        }

        internal void Stage(MetadataEdit edit)
        {
            if (LyricsTarget is not null) {
                using var destination = new FileStream(LyricsTemporary!, FileMode.CreateNew, FileAccess.Write, FileShare.None);
                if (LyricsText is not null) {
                    byte[] bytes = new UTF8Encoding(false, true).GetBytes(LyricsText);
                    destination.Write(bytes);
                }
                else {
                    using var original = File.OpenRead(LyricsSource!);
                    original.CopyTo(destination);
                }
            }
            if (!edit.HasTags) return;
            using (var destination = new FileStream(Temporary, FileMode.CreateNew, FileAccess.Write, FileShare.None)) {
                Staged = true;
                using var original = File.OpenRead(Source);
                original.CopyTo(destination);
            }
            using (TagLib.File file = TagLib.File.Create(Temporary)) {
                if (edit.Title is not null) file.Tag.Title = edit.Title;
                if (edit.Artist is not null) file.Tag.Performers = edit.Artist.Length == 0 ? [] : [edit.Artist];
                if (edit.Album is not null) file.Tag.Album = edit.Album;
                if (edit.Artwork is not null) {
                    if (!edit.ReplaceArtwork && file.Tag.Pictures.Length > 0) {
                        throw new InvalidOperationException("Artwork already exists. Select explicit replacement to overwrite it.");
                    }
                    var picture = new TagLib.Picture(new TagLib.ByteVector(edit.Artwork)) { Type = TagLib.PictureType.FrontCover };
                    file.Tag.Pictures = [picture, .. file.Tag.Pictures.Where(p => p.Type != TagLib.PictureType.FrontCover)];
                }
                // Windows uses IART/IPRD rather than TagLib's ISTR/DIRC RIFF mappings.
                if (file.GetTag(TagLib.TagTypes.RiffInfo, false) is TagLib.Riff.InfoTag info) {
                    if (edit.Artist is not null) info.SetValue("IART", edit.Artist);
                    if (edit.Album is not null) info.SetValue("IPRD", edit.Album);
                }
                file.Save();
            }
            using TagLib.File check = TagLib.File.Create(Temporary);
            if (edit.Title is not null && (check.Tag.Title ?? "") != edit.Title ||
                edit.Artist is not null && string.Join("; ", check.Tag.Performers) != edit.Artist ||
                edit.Album is not null && (check.Tag.Album ?? "") != edit.Album ||
                edit.Artwork is not null && !check.Tag.Pictures.Any(p => p.Data.Data.SequenceEqual(edit.Artwork))) {
                throw new InvalidDataException($"The requested tags could not be verified: {Source}");
            }
        }

        internal void CheckUnchanged()
        {
            var info = new FileInfo(Source);
            if (info.Length != originalLength || info.LastWriteTimeUtc != originalWriteTime) {
                throw new IOException($"The file changed while its edits were being prepared. Please try again:\n{Source}");
            }
            if (LyricsTarget is not null && (File.Exists(LyricsTarget) != lyricsExisted ||
                lyricsExisted && (new FileInfo(LyricsTarget).Length != lyricsLength ||
                    File.GetLastWriteTimeUtc(LyricsTarget) != lyricsWriteTime))) {
                throw new IOException("The destination lyrics changed while preparing the edit. Please try again.");
            }
        }

        internal void Commit()
        {
            if (Staged) {
                File.Replace(Temporary, Source, Backup);
                Replaced = true;
            }
            if (!string.Equals(Source, Target, StringComparison.Ordinal)) {
                File.Move(Source, Target);
                renamed = true;
            }
            if (LyricsTarget is not null) {
                if (lyricsExisted) {
                    File.Replace(LyricsTemporary!, LyricsTarget, LyricsBackup);
                    LyricsReplaced = true;
                }
                else {
                    File.Move(LyricsTemporary!, LyricsTarget);
                    copiedLyrics = true;
                }
            }
        }

        internal void Rollback()
        {
            var errors = new List<string>();
            try {
                if (copiedLyrics) File.Delete(LyricsTarget!);
                if (LyricsReplaced) {
                    File.Replace(LyricsBackup!, LyricsTarget!, null);
                    LyricsReplaced = false;
                }
            }
            catch (Exception ex) when (IsEditError(ex)) { errors.Add(ex.Message); }
            try {
                if (renamed) {
                    File.Move(Target, Source);
                    renamed = false;
                }
                if (Replaced) {
                    File.Replace(Backup, Source, null);
                    Replaced = false;
                }
            }
            catch (Exception ex) when (IsEditError(ex)) { errors.Add(ex.Message); }
            if (errors.Count > 0) throw new IOException(string.Join("\n", errors));
        }
    }
}
