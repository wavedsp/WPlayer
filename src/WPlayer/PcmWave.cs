using System.IO;
using System.Text;

namespace WPlayer;

public static class PcmWave
{
    public static void WriteHeader(Stream stream, long dataLength, int rate, int channels, int bits)
    {
        if (rate is < 8000 or > 192000 || channels is < 1 or > 2 || bits is not (8 or 16 or 24 or 32)) {
            throw new InvalidDataException("Unsupported PCM format.");
        }
        int align = channels * (bits / 8);
        if (dataLength <= 0 || dataLength > uint.MaxValue - 37L || dataLength % align != 0) {
            throw new InvalidDataException("PCM data must contain complete sample frames and fit in a RIFF WAV file (under 4 GB).");
        }
        using var writer = new BinaryWriter(stream, Encoding.ASCII, true);
        uint paddedLength = checked((uint)(dataLength + (dataLength & 1)));
        writer.Write("RIFF"u8);
        writer.Write(paddedLength + 36);
        writer.Write("WAVEfmt "u8);
        writer.Write(16);
        writer.Write((short)1);
        writer.Write((short)channels);
        writer.Write(rate);
        writer.Write(rate * align);
        writer.Write((short)align);
        writer.Write((short)bits);
        writer.Write("data"u8);
        writer.Write((uint)dataLength);
    }

    public static async Task WrapRawAsync(string source, string destination, PlayerSettings settings, CancellationToken token)
    {
        bool created = false;
        try {
            await using var input = new FileStream(source, FileMode.Open, FileAccess.Read, FileShare.Read, 65536, true);
            await using var output = new FileStream(destination, FileMode.CreateNew, FileAccess.Write, FileShare.None, 65536, true);
            created = true;
            WriteHeader(output, input.Length, settings.RawSampleRate, settings.RawChannels, settings.RawBitsPerSample);
            await input.CopyToAsync(output, token).ConfigureAwait(false);
            if ((input.Length & 1) != 0) {
                output.WriteByte(0);
            }
        }
        catch {
            if (created) File.Delete(destination);
            throw;
        }
    }

    public static void ReadMetadata(Track track, PlayerSettings settings)
    {
        var info = new FileInfo(track.FilePath);
        track.Size = info.Length;
        if (track.IsRaw) {
            int align = settings.RawChannels * settings.RawBitsPerSample / 8;
            if (info.Length == 0 || info.Length % align != 0) {
                throw new InvalidDataException("Raw PCM data does not contain complete sample frames.");
            }
            track.SampleRate = settings.RawSampleRate;
            track.Channels = settings.RawChannels;
            track.BitsPerSample = settings.RawBitsPerSample;
            track.DurationSeconds = info.Length / (double)(settings.RawSampleRate * align);
            return;
        }
        if (!Path.GetExtension(track.FilePath).Equals(".wav", StringComparison.OrdinalIgnoreCase)) {
            return;
        }
        using var reader = new BinaryReader(File.OpenRead(track.FilePath));
        if (reader.BaseStream.Length < 12 || reader.ReadUInt32() != 0x46464952) {
            throw new InvalidDataException("Not a RIFF WAV file.");
        }
        reader.ReadUInt32();
        if (reader.ReadUInt32() != 0x45564157) {
            throw new InvalidDataException("Not a WAVE file.");
        }
        uint byteRate = 0;
        long dataLength = 0;
        while (reader.BaseStream.Position + 8 <= reader.BaseStream.Length) {
            uint chunk = reader.ReadUInt32();
            uint length = reader.ReadUInt32();
            long end = reader.BaseStream.Position + length;
            if (end > reader.BaseStream.Length) {
                throw new InvalidDataException("The WAV file is truncated.");
            }
            if (chunk == 0x20746d66 && length >= 16) {
                reader.ReadUInt16();
                track.Channels = reader.ReadUInt16();
                track.SampleRate = checked((int)reader.ReadUInt32());
                byteRate = reader.ReadUInt32();
                reader.ReadUInt16();
                track.BitsPerSample = reader.ReadUInt16();
            }
            else if (chunk == 0x61746164) {
                dataLength += length;
            }
            reader.BaseStream.Position = Math.Min(end + (length & 1), reader.BaseStream.Length);
        }
        if (byteRate > 0) {
            track.DurationSeconds = dataLength / (double)byteRate;
        }
    }
}
