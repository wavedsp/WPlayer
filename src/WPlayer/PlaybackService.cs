using System.Runtime.InteropServices;
using System.Text;
using System.Windows.Threading;
using Microsoft.Win32.SafeHandles;

namespace WPlayer;

public sealed class PlaybackService : IDisposable
{
    private readonly DispatcherTimer timer;
    private readonly StringBuilder error = new(1024);
    private readonly TaskCompletionSource initialized = new(TaskCreationOptions.RunContinuationsAsynchronously);
    private NativeHandle? engine;
    private TaskCompletionSource? opening;
    private ulong request;
    private ulong control;
    private NativeState lastState;
    private bool disposed;

    public Track? Current { get; private set; }
    public bool IsPlaying { get; private set; }
    public bool IsOpening { get; private set; }
    public double Duration { get; private set; }
    public double Position { get; private set; }
    public double Volume { get; private set; } = 0.75;
    public string? InitializationError { get; private set; }
    internal ulong BytesRead { get; private set; }
    internal string StartupDiagnostic { get; private set; } = "";
    internal double NativeCreateMilliseconds { get; private set; }
    internal bool HasPendingCommand { get; private set; }
    public ulong Underruns { get; private set; }
    internal double BufferedMilliseconds { get; private set; }
    internal double MaxDecodeReadMilliseconds { get; private set; }
    public event EventHandler? Changed;
    public event EventHandler? Ended;
    public event EventHandler<string>? Failed;
    public event EventHandler<string>? Warning;

    public PlaybackService()
    {
        timer = new DispatcherTimer(DispatcherPriority.Background) { Interval = TimeSpan.FromMilliseconds(15) };
        timer.Tick += (_, _) => Poll();
        try {
            var creation = System.Diagnostics.Stopwatch.StartNew();
            Marshal.ThrowExceptionForHR(Native.Create(out IntPtr pointer));
            engine = new NativeHandle(pointer);
            NativeCreateMilliseconds = creation.Elapsed.TotalMilliseconds;
            timer.Start();
        }
        catch (Exception ex) when (ex is COMException or DllNotFoundException or EntryPointNotFoundException or BadImageFormatException) {
            InitializationError = ex.Message;
            initialized.TrySetResult();
        }
    }

    public Task InitializeAsync() => initialized.Task;

    public async Task OpenAsync(Track track, PlayerSettings settings, bool autoPlay = true)
    {
        ObjectDisposedException.ThrowIf(disposed, this);
        Close();
        Current = track;
        IsOpening = true;
        lastState = NativeState.Opening;
        var completion = new TaskCompletionSource(TaskCreationOptions.RunContinuationsAsynchronously);
        opening = completion;
        ulong openingRequest = request;
        Changed?.Invoke(this, EventArgs.Empty);
        try {
            await InitializeAsync();
            if (disposed || request != openingRequest) return;
            if (engine is null) throw new COMException(InitializationError ?? "The native audio engine is unavailable.");
            Marshal.ThrowExceptionForHR(Native.Open(engine, request, track.FilePath, track.IsRaw ? 1 : 0,
                settings.RawSampleRate, settings.RawChannels, settings.RawBitsPerSample, autoPlay ? 1 : 0, Volume));
            timer.Start();
        }
        catch (Exception ex) when (ex is COMException or DllNotFoundException or EntryPointNotFoundException or BadImageFormatException) {
            ReportFailure(ex.Message);
        }
        await completion.Task;
    }

    public void Toggle()
    {
        if (Current is null || IsOpening) return;
        if (!Send(IsPlaying ? Operation.Pause : Operation.Play)) return;
        IsPlaying = !IsPlaying;
        Current.IsPlaying = IsPlaying;
        Changed?.Invoke(this, EventArgs.Empty);
    }

    public void Seek(double seconds)
    {
        if (Current is null || IsOpening || Duration <= 0 || !double.IsFinite(seconds)) return;
        double target = Math.Clamp(seconds, 0, Math.Max(0, Duration - 0.001));
        if (!Send(Operation.Seek, target)) return;
        Position = target;
        Changed?.Invoke(this, EventArgs.Empty);
    }

    public void Stop()
    {
        if (IsOpening) {
            Close();
            return;
        }
        if (Current is null || !Send(Operation.Stop)) return;
        IsPlaying = false;
        Current.IsPlaying = false;
        Position = 0;
        Changed?.Invoke(this, EventArgs.Empty);
    }

    public void SetVolume(double volume)
    {
        if (!double.IsFinite(volume)) throw new ArgumentOutOfRangeException(nameof(volume));
        Volume = Math.Clamp(volume, 0, 1);
        if (Current is not null && !IsOpening) Send(Operation.Volume, Volume);
    }

    private bool Send(Operation operation, double value = 0)
    {
        if (engine is null) return false;
        try {
            Marshal.ThrowExceptionForHR(Native.Command(engine, request, ++control, (int)operation, value));
            HasPendingCommand = true;
            return true;
        }
        catch (COMException ex) {
            ReportFailure(ex.Message);
            return false;
        }
    }

    private void Poll()
    {
        if (engine is null) return;
        Native.GetState(engine, out Snapshot snapshot, error, (uint)error.Capacity);
        if (!initialized.Task.IsCompleted) {
            if (snapshot.State == NativeState.Opening) return;
            if (snapshot.State == NativeState.Failed) {
                InitializationError = error.Length > 0 ? error.ToString() : $"Audio initialization failed (0x{snapshot.Error:X8}).";
            }
            initialized.TrySetResult();
            if (Current is null) timer.Stop();
            return;
        }
        if (Current is not { } track) return;
        if (snapshot.Request != request && !(snapshot.Request == 0 && snapshot.State == NativeState.Failed)) return;
        if (snapshot.State == NativeState.Failed) {
            ReportFailure(error.Length > 0 ? error.ToString() : $"Native playback failed (0x{snapshot.Error:X8}).");
            return;
        }
        if (snapshot.Control < control) return;
        HasPendingCommand = false;
        if (snapshot.State is NativeState.Opening or NativeState.Closed) return;
        Duration = snapshot.Duration;
        Position = snapshot.Position;
        BytesRead = snapshot.BytesRead;
        BufferedMilliseconds = snapshot.BufferedMs;
        MaxDecodeReadMilliseconds = snapshot.MaxReadMs;
        bool underrun = snapshot.Underruns > Underruns;
        Underruns = snapshot.Underruns;
        StartupDiagnostic = $"create={NativeCreateMilliseconds:0} source={snapshot.SourceMs:0} device={snapshot.DeviceMs:0} output={snapshot.OutputMs:0} ms";
        IsPlaying = snapshot.State == NativeState.Playing;
        track.IsPlaying = IsPlaying;
        bool opened = IsOpening;
        IsOpening = false;
        if (opened) {
            track.Issue = "";
            if (Duration > 0) track.DurationSeconds = Duration;
            track.SampleRate = snapshot.Rate;
            track.Channels = snapshot.Channels;
            if (track.IsRaw || track.Format == "WAV") track.BitsPerSample = snapshot.Bits;
            opening?.TrySetResult();
            opening = null;
            Send(Operation.Volume, Volume);
        }
        bool changed = opened || lastState != snapshot.State;
        bool ended = snapshot.State == NativeState.Ended && lastState != NativeState.Ended;
        lastState = snapshot.State;
        if (changed) Changed?.Invoke(this, EventArgs.Empty);
        if (underrun) Warning?.Invoke(this, $"Playback rebuffered after an audio underrun ({Underruns}); no source samples were skipped.");
        if (ended) Ended?.Invoke(this, EventArgs.Empty);
    }

    private void ReportFailure(string message)
    {
        Track? track = Current;
        Close();
        if (track is not null) track.Issue = message;
        Failed?.Invoke(this, $"{track?.FileName}: {message}");
    }

    public void Close()
    {
        if (initialized.Task.IsCompleted) timer.Stop();
        request++;
        control = 0;
        if (engine is not null && !engine.IsClosed) {
            Marshal.ThrowExceptionForHR(Native.Command(engine, request, control, (int)Operation.Close, 0));
        }
        opening?.TrySetResult();
        opening = null;
        if (Current is not null) Current.IsPlaying = false;
        Current = null;
        IsPlaying = false;
        IsOpening = false;
        Duration = Position = 0;
        BytesRead = 0;
        Underruns = 0;
        BufferedMilliseconds = MaxDecodeReadMilliseconds = 0;
        HasPendingCommand = false;
        lastState = NativeState.Closed;
        Changed?.Invoke(this, EventArgs.Empty);
    }

    internal async Task CloseAsync()
    {
        Close();
        ulong closingRequest = request;
        await InitializeAsync();
        if (engine is null || InitializationError is not null) return;
        var wait = System.Diagnostics.Stopwatch.StartNew();
        while (true) {
            ObjectDisposedException.ThrowIf(disposed, this);
            if (request != closingRequest) throw new InvalidOperationException("Playback changed while closing the file.");
            Native.GetState(engine, out Snapshot snapshot, error, (uint)error.Capacity);
            if (snapshot.Request == closingRequest && snapshot.State == NativeState.Closed) return;
            if (snapshot.State == NativeState.Failed) throw new System.IO.IOException(error.ToString());
            if (wait.Elapsed > TimeSpan.FromSeconds(5)) {
                throw new System.IO.IOException("The audio engine did not release the file in time. Please try again.");
            }
            await Task.Delay(15);
        }
    }

    public void Dispose()
    {
        if (disposed) return;
        disposed = true;
        Close();
        initialized.TrySetResult();
        timer.Stop();
        engine?.Dispose();
        engine = null;
    }

    private enum Operation { Open, Close, Play, Pause, Stop, Seek, Volume }
    private enum NativeState { Closed, Opening, Playing, Paused, Stopped, Ended, Failed }

    [StructLayout(LayoutKind.Sequential)]
    private struct Snapshot
    {
        public ulong Request;
        public double Duration;
        public double Position;
        public ulong BytesRead;
        public ulong Control;
        public NativeState State;
        public int Error;
        public int Rate;
        public int Channels;
        public int Bits;
        public double SourceMs;
        public double DeviceMs;
        public double OutputMs;
        public ulong Underruns;
        public double BufferedMs;
        public double MaxReadMs;
        public double DeviceBufferMs;
    }

    private sealed class NativeHandle : SafeHandleZeroOrMinusOneIsInvalid
    {
        public NativeHandle(IntPtr pointer) : base(true)
        {
            SetHandle(pointer);
        }
        protected override bool ReleaseHandle()
        {
            Native.Destroy(handle);
            return true;
        }
    }

    private static class Native
    {
        [DllImport("wplayer_native.dll", EntryPoint = "WP_Create", CallingConvention = CallingConvention.Cdecl)]
        public static extern int Create(out IntPtr engine);
        [DllImport("wplayer_native.dll", EntryPoint = "WP_Destroy", CallingConvention = CallingConvention.Cdecl)]
        public static extern void Destroy(IntPtr engine);
        [DllImport("wplayer_native.dll", EntryPoint = "WP_Open", CallingConvention = CallingConvention.Cdecl, CharSet = CharSet.Unicode)]
        public static extern int Open(NativeHandle engine, ulong request, string path,
            int raw, int rate, int channels, int bits, int autoPlay, double volume);
        [DllImport("wplayer_native.dll", EntryPoint = "WP_Command", CallingConvention = CallingConvention.Cdecl)]
        public static extern int Command(NativeHandle engine, ulong request, ulong control, int operation, double value);
        [DllImport("wplayer_native.dll", EntryPoint = "WP_GetState", CallingConvention = CallingConvention.Cdecl, CharSet = CharSet.Unicode)]
        public static extern void GetState(NativeHandle engine, out Snapshot snapshot, StringBuilder error, uint count);
    }
}
