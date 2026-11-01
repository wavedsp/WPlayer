using System.Runtime.InteropServices;
using System.Buffers.Binary;
using System.IO;
using System.Text;

namespace WPlayer.Tests;

internal static class MediaFixtures
{
    internal static void WriteId3(string destination, string source, string frameName, byte[] payload)
    {
        byte[] frameSize = new byte[4];
        BinaryPrimitives.WriteInt32BigEndian(frameSize, payload.Length);
        byte[] frame = [.. Encoding.ASCII.GetBytes(frameName), .. frameSize, 0, 0, .. payload];
        int size = frame.Length;
        byte[] tag = [.. "ID3"u8, 3, 0, 0, (byte)(size >> 21 & 127), (byte)(size >> 14 & 127),
            (byte)(size >> 7 & 127), (byte)(size & 127), .. frame];
        byte[] original = File.ReadAllBytes(source);
        int offset = 0;
        if (original.AsSpan(0, 3).SequenceEqual("ID3"u8)) {
            offset = 10 + (original[6] << 21 | original[7] << 14 | original[8] << 7 | original[9]);
            if (original[3] == 4 && (original[5] & 16) != 0) offset += 10;
        }
        File.WriteAllBytes(destination, [.. tag, .. original.AsSpan(offset)]);
    }

    internal static void WriteLyrics(string destination, string source, string text)
    {
        if (Path.GetExtension(source) == ".mp3") {
            WriteId3(destination, source, "USLT", [1, .. "eng"u8, 255, 254, 0, 0, 255, 254, .. Encoding.Unicode.GetBytes(text)]);
            return;
        }
        byte[] original = File.ReadAllBytes(source);
        int headerLength = checked((int)BinaryPrimitives.ReadUInt64LittleEndian(original.AsSpan(16)));
        Guid descriptionId = new("D2D0A440-E307-11D2-97F0-00A0C95EA850");
        int insertAt = headerLength, replaceLength = 0;
        for (int position = 30; position < headerLength;) {
            int length = checked((int)BinaryPrimitives.ReadUInt64LittleEndian(original.AsSpan(position + 16)));
            if (new Guid(original.AsSpan(position, 16)) == descriptionId) {
                insertAt = position;
                replaceLength = length;
                break;
            }
            position += length;
        }
        using var payload = new MemoryStream();
        using (var writer = new BinaryWriter(payload, Encoding.Unicode, leaveOpen: true)) {
            byte[] name = Encoding.Unicode.GetBytes("WM/Lyrics\0");
            byte[] words = Encoding.Unicode.GetBytes(text + "\0");
            writer.Write((ushort)1);
            writer.Write((ushort)name.Length);
            writer.Write(name);
            writer.Write((ushort)0);
            writer.Write((ushort)words.Length);
            writer.Write(words);
        }
        byte[] descriptor = payload.ToArray();
        if (replaceLength > 0) {
            ushort count = BinaryPrimitives.ReadUInt16LittleEndian(original.AsSpan(insertAt + 24));
            descriptor = [0, 0, .. original.AsSpan(insertAt + 26, replaceLength - 26), .. descriptor.AsSpan(2)];
            BinaryPrimitives.WriteUInt16LittleEndian(descriptor, (ushort)(count + 1));
        }
        byte[] objectSize = new byte[8];
        BinaryPrimitives.WriteUInt64LittleEndian(objectSize, (ulong)(24 + descriptor.Length));
        byte[] extra = [.. descriptionId.ToByteArray(), .. objectSize, .. descriptor];
        int added = extra.Length - replaceLength;
        BinaryPrimitives.WriteUInt64LittleEndian(original.AsSpan(16), (ulong)(headerLength + added));
        if (replaceLength == 0) {
            BinaryPrimitives.WriteUInt32LittleEndian(original.AsSpan(24), BinaryPrimitives.ReadUInt32LittleEndian(original.AsSpan(24)) + 1);
        }
        for (int position = 30; position < headerLength;) {
            if (new Guid(original.AsSpan(position, 16)) == new Guid("8CABDCA1-A947-11CF-8EE4-00C00C205365")) {
                BinaryPrimitives.WriteUInt64LittleEndian(original.AsSpan(position + 40), (ulong)(original.Length + added));
            }
            position += checked((int)BinaryPrimitives.ReadUInt64LittleEndian(original.AsSpan(position + 16)));
        }
        File.WriteAllBytes(destination, [.. original.AsSpan(0, insertAt), .. extra, .. original.AsSpan(insertAt + replaceLength)]);
    }

    private static readonly Guid Major = new("48eba18e-f8c9-4687-bf11-0a74c9f96a8f");
    private static readonly Guid Subtype = new("f7e34c9a-42e8-4714-b74b-cb29d72c35e5");
    private static readonly Guid Audio = new("73647561-0000-0010-8000-00aa00389b71");
    private static readonly Guid Pcm = new("00000001-0000-0010-8000-00aa00389b71");
    private static readonly Guid Rate = new("5faeeae7-0290-4c31-9e8a-c534f68d9dba");
    private static readonly Guid Channels = new("37e48bf5-645e-4c5b-89de-ada9e29b696a");
    private static readonly Guid Bits = new("f2deb57f-40fa-4764-aa33-ed4f2d1ff669");
    private static readonly Guid ByteRate = new("1aab75c8-cfef-451c-ab95-ac034b8e1731");
    private static readonly Guid BlockAlign = new("322de230-9eeb-43bd-ab7a-ff412251541d");
    private const int AudioStream = unchecked((int)0xfffffffd);

    public static void Encode(string source, string destination, bool wma)
    {
        Marshal.ThrowExceptionForHR(MFStartup(0x20070, 0));
        IReader? reader = null;
        IWriter? writer = null;
        IType? input = null;
        IType? output = null;
        try {
            Console.WriteLine("Encoding fixture: " + destination);
            MFCreateSourceReaderFromURL(source, IntPtr.Zero, out reader);
            MFCreateMediaType(out input);
            input.SetGUID(Major, Audio);
            input.SetGUID(Subtype, Pcm);
            input.SetUINT32(Rate, 44100);
            input.SetUINT32(Channels, 2);
            input.SetUINT32(Bits, 16);
            input.SetUINT32(BlockAlign, 4);
            input.SetUINT32(ByteRate, 44100 * 4);
            reader.SetCurrentMediaType(AudioStream, IntPtr.Zero, input);
            MFCreateSinkWriterFromURL(destination, IntPtr.Zero, IntPtr.Zero, out writer);
            var codec = new Guid(wma ? "00000161-0000-0010-8000-00aa00389b71" : "00000055-0000-0010-8000-00aa00389b71");
            MFTranscodeGetAudioOutputAvailableTypes(codec, 0x3f, IntPtr.Zero, out ICollection available);
            try {
                available.GetElementCount(out int count);
                for (int index = 0; index < count; index++) {
                    available.GetElement(index, out object item);
                    var candidate = (IType)item;
                    candidate.GetUINT32(Rate, out int rate);
                    candidate.GetUINT32(Channels, out int channels);
                    candidate.GetUINT32(ByteRate, out int byteRate);
                    if (rate == 44100 && channels == 2 && byteRate is >= 12000 and <= 24000) {
                        output = candidate;
                        break;
                    }
                    Marshal.ReleaseComObject(candidate);
                }
            }
            finally {
                Marshal.ReleaseComObject(available);
            }
            if (output is null) throw new InvalidOperationException("No matching stereo encoder media type.");
            writer.AddStream(output, out int stream);
            writer.SetInputMediaType(stream, input, IntPtr.Zero);
            writer.BeginWriting();
            while (true) {
                reader.ReadSample(AudioStream, 0, out _, out int flags, out _, out IntPtr sample);
                try {
                    if (sample != IntPtr.Zero) writer.WriteSample(stream, sample);
                }
                finally {
                    if (sample != IntPtr.Zero) Marshal.Release(sample);
                }
                if ((flags & 2) != 0) break;
            }
            writer.FinalizeWriting();
        }
        finally {
            if (output is not null) Marshal.ReleaseComObject(output);
            if (input is not null) Marshal.ReleaseComObject(input);
            if (writer is not null) Marshal.ReleaseComObject(writer);
            if (reader is not null) Marshal.ReleaseComObject(reader);
            Marshal.ThrowExceptionForHR(MFShutdown());
        }
    }

    [DllImport("mfplat.dll", ExactSpelling = true)] private static extern int MFStartup(int version, int flags);
    [DllImport("mfplat.dll", ExactSpelling = true)] private static extern int MFShutdown();
    [DllImport("mfplat.dll", ExactSpelling = true, PreserveSig = false)] private static extern void MFCreateMediaType(out IType type);
    [DllImport("mf.dll", ExactSpelling = true, PreserveSig = false)]
    private static extern void MFTranscodeGetAudioOutputAvailableTypes(in Guid subtype, int flags, IntPtr attributes, out ICollection types);
    [DllImport("mfreadwrite.dll", ExactSpelling = true, CharSet = CharSet.Unicode, PreserveSig = false)]
    private static extern void MFCreateSourceReaderFromURL(string url, IntPtr attributes, out IReader reader);
    [DllImport("mfreadwrite.dll", ExactSpelling = true, CharSet = CharSet.Unicode, PreserveSig = false)]
    private static extern void MFCreateSinkWriterFromURL(string url, IntPtr stream, IntPtr attributes, out IWriter writer);

    [ComImport, Guid("5bc8a76b-869a-46a3-9b03-fa218a66aebe"), InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
    private interface ICollection
    {
        void GetElementCount(out int count);
        void GetElement(int index, [MarshalAs(UnmanagedType.IUnknown)] out object item);
    }

    [ComImport, Guid("44ae0fa8-ea31-4109-8d2e-4cae4997c555"), InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
    private interface IType
    {
        void GetItem(in Guid key, IntPtr value);
        void GetItemType(in Guid key, out int type);
        void CompareItem(in Guid key, IntPtr value, [MarshalAs(UnmanagedType.Bool)] out bool result);
        void Compare(IntPtr other, int match, [MarshalAs(UnmanagedType.Bool)] out bool result);
        void GetUINT32(in Guid key, out int value);
        void GetUINT64(in Guid key, out long value);
        void GetDouble(in Guid key, out double value);
        void GetGUID(in Guid key, out Guid value);
        void GetStringLength(in Guid key, out int length);
        void GetString(in Guid key, IntPtr value, int size, out int length);
        void GetAllocatedString(in Guid key, out IntPtr value, out int length);
        void GetBlobSize(in Guid key, out int size);
        void GetBlob(in Guid key, IntPtr value, int size, out int length);
        void GetAllocatedBlob(in Guid key, out IntPtr value, out int size);
        void GetUnknown(in Guid key, in Guid iid, out IntPtr value);
        void SetItem(in Guid key, IntPtr value);
        void DeleteItem(in Guid key);
        void DeleteAllItems();
        void SetUINT32(in Guid key, int value);
        void SetUINT64(in Guid key, long value);
        void SetDouble(in Guid key, double value);
        void SetGUID(in Guid key, in Guid value);
    }

    [ComImport, Guid("70ae66f2-c809-4e4f-8915-bdcb406b7993"), InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
    private interface IReader
    {
        void GetStreamSelection(int stream, [MarshalAs(UnmanagedType.Bool)] out bool selected);
        void SetStreamSelection(int stream, [MarshalAs(UnmanagedType.Bool)] bool selected);
        void GetNativeMediaType(int stream, int index, out IType type);
        void GetCurrentMediaType(int stream, out IType type);
        void SetCurrentMediaType(int stream, IntPtr reserved, IType type);
        void SetCurrentPosition(in Guid format, IntPtr position);
        void ReadSample(int stream, int control, out int actual, out int flags, out long time, out IntPtr sample);
    }

    [ComImport, Guid("3137f1cd-fe5e-4805-a5d8-fb477448cb3d"), InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
    private interface IWriter
    {
        void AddStream(IType type, out int stream);
        void SetInputMediaType(int stream, IType type, IntPtr attributes);
        void BeginWriting();
        void WriteSample(int stream, IntPtr sample);
        void SendStreamTick(int stream, long timestamp);
        void PlaceMarker(int stream, IntPtr context);
        void NotifyEndOfSegment(int stream);
        void Flush(int stream);
        void FinalizeWriting();
    }
}
