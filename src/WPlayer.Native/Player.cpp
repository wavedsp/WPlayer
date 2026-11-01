#include <windows.h>
#include <audioclient.h>
#include <mmdeviceapi.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <mferror.h>
#include <wmcodecdsp.h>
#include <propvarutil.h>
#include <avrt.h>
#include <wrl/client.h>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstring>
#include <deque>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

using Microsoft::WRL::ComPtr;

namespace {

constexpr DWORD FirstAudio = static_cast<DWORD>(MF_SOURCE_READER_FIRST_AUDIO_STREAM);
constexpr DWORD AllStreams = static_cast<DWORD>(MF_SOURCE_READER_ALL_STREAMS);
constexpr DWORD MediaSource = static_cast<DWORD>(MF_SOURCE_READER_MEDIASOURCE);

struct Failure {
    HRESULT code;
    std::wstring message;
};

void Check(HRESULT result, const wchar_t* operation)
{
    if (SUCCEEDED(result)) return;
    wchar_t system[512]{};
    FormatMessageW(FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS,
        nullptr, static_cast<DWORD>(result), 0, system, 512, nullptr);
    wchar_t code[32]{};
    swprintf_s(code, L" (0x%08X)", static_cast<unsigned>(result));
    throw Failure{result, std::wstring(operation) + code + L"\n" + system};
}

class Handle {
    HANDLE value_ = nullptr;
public:
    explicit Handle(HANDLE value = nullptr) : value_(value)
    {
        if (value == INVALID_HANDLE_VALUE || value == nullptr) {
            DWORD error = GetLastError();
            Check(HRESULT_FROM_WIN32(error ? error : ERROR_INVALID_HANDLE), L"Create file or event");
        }
    }
    ~Handle()
    {
        if (value_ && value_ != INVALID_HANDLE_VALUE) CloseHandle(value_);
    }
    Handle(const Handle&) = delete;
    Handle& operator=(const Handle&) = delete;
    operator HANDLE() const { return value_; }
};

struct Format {
    WAVEFORMATEXTENSIBLE wave{};
    const WAVEFORMATEX* Get() const { return &wave.Format; }
    unsigned Align() const { return wave.Format.nBlockAlign; }
    unsigned Rate() const { return wave.Format.nSamplesPerSec; }
    void Validate() const
    {
        const auto& f = wave.Format;
        if (f.nChannels < 1 || f.nChannels > 2 || f.nSamplesPerSec < 8000 ||
            f.nSamplesPerSec > 192000 || f.nBlockAlign == 0 || f.wBitsPerSample == 0 ||
            f.nBlockAlign != f.nChannels * ((f.wBitsPerSample + 7) / 8)) {
            throw Failure{MF_E_INVALIDMEDIATYPE, L"Unsupported or inconsistent mono/stereo audio format."};
        }
    }
};

class Reader {
public:
    Format format;
    double duration = 0;
    uint64_t bytesRead = 0;
    virtual unsigned Read(BYTE* destination, unsigned frames) = 0;
    virtual double Seek(double seconds) = 0;
    virtual ~Reader() = default;
};

struct UnsupportedWaveEncoding {};

class PcmReader final : public Reader {
    Handle file_;
    uint64_t offset_ = 0;
    uint64_t length_ = 0;
    uint64_t position_ = 0;
    uint64_t fileSize_ = 0;

    void Position(uint64_t value)
    {
        LARGE_INTEGER target{};
        target.QuadPart = static_cast<LONGLONG>(value);
        if (!SetFilePointerEx(file_, target, nullptr, FILE_BEGIN)) {
            Check(HRESULT_FROM_WIN32(GetLastError()), L"Seek PCM file");
        }
    }

    void Exact(void* data, DWORD length)
    {
        DWORD read = 0;
        if (!ReadFile(file_, data, length, &read, nullptr)) {
            Check(HRESULT_FROM_WIN32(GetLastError()), L"Read PCM file");
        }
        if (read != length) throw Failure{MF_E_INVALID_FILE_FORMAT, L"The audio file is truncated."};
    }

public:
    PcmReader(const wchar_t* path, bool raw, int rate, int channels, int bits)
        : file_(CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE,
            nullptr, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, nullptr))
    {
        LARGE_INTEGER size{};
        if (!GetFileSizeEx(file_, &size)) Check(HRESULT_FROM_WIN32(GetLastError()), L"Read PCM file size");
        fileSize_ = static_cast<uint64_t>(size.QuadPart);
        if (raw) {
            if (channels < 1 || channels > 2 || rate < 8000 || rate > 192000 ||
                (bits != 8 && bits != 16 && bits != 24 && bits != 32)) {
                throw Failure{E_INVALIDARG, L"Invalid raw PCM sample rate, channels, or bit depth."};
            }
            auto& f = format.wave.Format;
            f.wFormatTag = WAVE_FORMAT_PCM;
            f.nChannels = static_cast<WORD>(channels);
            f.nSamplesPerSec = static_cast<DWORD>(rate);
            f.wBitsPerSample = static_cast<WORD>(bits);
            f.nBlockAlign = static_cast<WORD>(channels * bits / 8);
            f.nAvgBytesPerSec = f.nSamplesPerSec * f.nBlockAlign;
            length_ = fileSize_;
        }
        else {
            uint32_t header[3]{};
            Exact(header, sizeof(header));
            if (header[0] != 0x46464952 || header[2] != 0x45564157) {
                throw UnsupportedWaveEncoding{};
            }
            bool foundFormat = false;
            bool foundData = false;
            uint64_t next = 12;
            while (next + 8 <= fileSize_ && (!foundFormat || !foundData)) {
                Position(next);
                uint32_t chunk[2]{};
                Exact(chunk, sizeof(chunk));
                uint64_t start = next + 8;
                uint64_t end = start + chunk[1];
                if (end > fileSize_) throw Failure{MF_E_INVALID_FILE_FORMAT, L"The WAV chunk exceeds the file size."};
                if (chunk[0] == 0x20746d66 && !foundFormat) {
                    if (chunk[1] < 16) throw Failure{MF_E_INVALID_FILE_FORMAT, L"The WAV format header is incomplete."};
                    DWORD count = std::min<DWORD>(chunk[1], sizeof(format.wave));
                    Exact(&format.wave, count);
                    auto& f = format.wave.Format;
                    if (chunk[1] == 16) f.cbSize = 0;
                    bool pcm = f.wFormatTag == WAVE_FORMAT_PCM;
                    bool floating = f.wFormatTag == WAVE_FORMAT_IEEE_FLOAT;
                    if (f.wFormatTag == WAVE_FORMAT_EXTENSIBLE && chunk[1] >= 40 && f.cbSize >= 22) {
                        pcm = format.wave.SubFormat == MFAudioFormat_PCM;
                        floating = format.wave.SubFormat == MFAudioFormat_Float;
                    }
                    if (!pcm && !floating) throw UnsupportedWaveEncoding{};
                    if ((floating && f.wBitsPerSample != 32) ||
                        (pcm && f.wBitsPerSample != 8 && f.wBitsPerSample != 16 &&
                            f.wBitsPerSample != 24 && f.wBitsPerSample != 32)) {
                        throw UnsupportedWaveEncoding{};
                    }
                    if (f.cbSize > sizeof(WAVEFORMATEXTENSIBLE) - sizeof(WAVEFORMATEX)) {
                        throw Failure{MF_E_INVALID_FILE_FORMAT, L"The WAV format extension is invalid."};
                    }
                    foundFormat = true;
                }
                else if (chunk[0] == 0x61746164 && !foundData) {
                    offset_ = start;
                    length_ = chunk[1];
                    foundData = true;
                }
                next = end + (chunk[1] & 1);
            }
            if (!foundFormat || !foundData) throw Failure{MF_E_INVALID_FILE_FORMAT, L"The WAV format or audio-data chunk is missing."};
        }
        format.Validate();
        if (length_ == 0 || length_ % format.Align() != 0) {
            throw Failure{MF_E_INVALID_FILE_FORMAT, L"PCM audio must contain complete sample frames."};
        }
        duration = static_cast<double>(length_ / format.Align()) / format.Rate();
        Position(offset_);
    }

    unsigned Read(BYTE* destination, unsigned frames) override
    {
        DWORD bytes = static_cast<DWORD>(std::min<uint64_t>(
            static_cast<uint64_t>(frames) * format.Align(), length_ - position_));
        if (bytes == 0) return 0;
        Exact(destination, bytes);
        position_ += bytes;
        bytesRead += bytes;
        return bytes / format.Align();
    }

    double Seek(double seconds) override
    {
        uint64_t frame = static_cast<uint64_t>(std::clamp(seconds, 0.0, duration) * format.Rate());
        position_ = std::min(frame * format.Align(), length_);
        Position(offset_ + position_);
        return static_cast<double>(position_ / format.Align()) / format.Rate();
    }
};

class MfReader final : public Reader {
    bool started_ = false;
    ComPtr<IMFSourceReader> reader_;
    ComPtr<IMFMediaBuffer> buffer_;
    BYTE* data_ = nullptr;
    bool locked_ = false;
    DWORD length_ = 0;
    DWORD consumed_ = 0;
    bool ended_ = false;
    LONGLONG seekTarget_ = 0;

    void ReleaseBuffer()
    {
        if (locked_) {
            Check(buffer_->Unlock(), L"Unlock decoded audio");
            locked_ = false;
        }
        data_ = nullptr;
        buffer_.Reset();
        length_ = consumed_ = 0;
    }

public:
    explicit MfReader(const wchar_t* path)
    {
        Check(MFStartup(MF_VERSION, MFSTARTUP_FULL), L"Start Windows media decoders (Windows N needs the Media Feature Pack)");
        started_ = true;
        try {
            Check(MFCreateSourceReaderFromURL(path, nullptr, &reader_), L"Open compressed audio");
            Check(reader_->SetStreamSelection(AllStreams, FALSE), L"Select audio stream");
            ComPtr<IMFMediaType> requested;
            Check(MFCreateMediaType(&requested), L"Create decoded audio format");
            Check(requested->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio), L"Set audio type");
            Check(requested->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_Float), L"Set floating-point decoded audio");
            Check(reader_->SetCurrentMediaType(FirstAudio, nullptr, requested.Get()), L"Select Windows audio decoder");
            Check(reader_->SetStreamSelection(FirstAudio, TRUE), L"Enable audio stream");
            ComPtr<IMFMediaType> actual;
            Check(reader_->GetCurrentMediaType(FirstAudio, &actual), L"Read decoded audio format");
            WAVEFORMATEX* wave = nullptr;
            UINT32 size = 0;
            Check(MFCreateWaveFormatExFromMFMediaType(actual.Get(), &wave, &size), L"Read decoder PCM format");
            if (size > sizeof(format.wave)) {
                CoTaskMemFree(wave);
                throw Failure{MF_E_INVALIDMEDIATYPE, L"The decoder returned an unsupported format extension."};
            }
            memcpy(&format.wave, wave, size);
            CoTaskMemFree(wave);
            format.Validate();
            PROPVARIANT value{};
            HRESULT result = reader_->GetPresentationAttribute(MediaSource, MF_PD_DURATION, &value);
            if (SUCCEEDED(result)) {
                if (value.vt == VT_UI8) duration = static_cast<double>(value.uhVal.QuadPart) / 10000000.0;
                else if (value.vt == VT_I8) duration = static_cast<double>(value.hVal.QuadPart) / 10000000.0;
            }
            PropVariantClear(&value);
        }
        catch (...) {
            reader_.Reset();
            MFShutdown();
            started_ = false;
            throw;
        }
    }

    ~MfReader()
    {
        if (locked_) buffer_->Unlock();
        buffer_.Reset();
        reader_.Reset();
        if (started_) MFShutdown();
    }

    unsigned Read(BYTE* destination, unsigned frames) override
    {
        unsigned written = 0;
        unsigned emptySamples = 0;
        while (written < frames) {
            if (consumed_ == length_) {
                ReleaseBuffer();
                if (ended_) break;
                DWORD flags = 0;
                LONGLONG timestamp = 0;
                ComPtr<IMFSample> sample;
                Check(reader_->ReadSample(FirstAudio, 0, nullptr, &flags, &timestamp, &sample), L"Decode audio");
                if (flags & (MF_SOURCE_READERF_CURRENTMEDIATYPECHANGED | MF_SOURCE_READERF_ERROR)) {
                    throw Failure{MF_E_INVALIDMEDIATYPE, L"The decoded audio format changed or the decoder failed."};
                }
                ended_ = (flags & MF_SOURCE_READERF_ENDOFSTREAM) != 0;
                if (!sample) {
                    if (++emptySamples > 256) throw Failure{MF_E_INVALID_FILE_FORMAT, L"The decoder returned no audio."};
                    continue;
                }
                Check(sample->ConvertToContiguousBuffer(&buffer_), L"Read decoded audio buffer");
                Check(buffer_->Lock(&data_, nullptr, &length_), L"Lock decoded audio");
                locked_ = true;
                if (length_ == 0) {
                    if (++emptySamples > 256) throw Failure{MF_E_INVALID_FILE_FORMAT, L"The decoder returned empty audio buffers."};
                    continue;
                }
                if (length_ % format.Align() != 0) throw Failure{MF_E_INVALID_FILE_FORMAT, L"The decoder returned an incomplete sample frame."};
                if (seekTarget_ >= 0) {
                    if (timestamp < seekTarget_) {
                        uint64_t skip = static_cast<uint64_t>(std::ceil(
                            static_cast<double>(seekTarget_ - timestamp) * format.Rate() / 10000000.0));
                        consumed_ = static_cast<DWORD>(std::min<uint64_t>(length_, skip * format.Align()));
                        if (consumed_ == length_) continue;
                    }
                    seekTarget_ = -1;
                }
            }
            unsigned count = std::min(frames - written, static_cast<unsigned>((length_ - consumed_) / format.Align()));
            memcpy(destination + written * format.Align(), data_ + consumed_, count * format.Align());
            consumed_ += count * format.Align();
            written += count;
            bytesRead += count * format.Align();
        }
        return written;
    }

    double Seek(double seconds) override
    {
        ReleaseBuffer();
        PROPVARIANT target{};
        target.vt = VT_I8;
        target.hVal.QuadPart = static_cast<LONGLONG>(seconds * 10000000);
        Check(reader_->SetCurrentPosition(GUID_NULL, target), L"Seek compressed audio");
        seekTarget_ = target.hVal.QuadPart;
        ended_ = false;
        return seconds;
    }
};

class ConvertedReader final : public Reader {
    std::unique_ptr<Reader> source_;
    ComPtr<IMFTransform> transform_;
    ComPtr<IMFSample> outputSample_;
    ComPtr<IMFMediaBuffer> outputBuffer_;
    std::vector<BYTE> pending_;
    unsigned consumed_ = 0;
    bool draining_ = false;
    uint64_t inputFrames_ = 0;

    static ComPtr<IMFMediaType> MediaType(const Format& format)
    {
        ComPtr<IMFMediaType> type;
        Check(MFCreateMediaType(&type), L"Create stream conversion format");
        Check(MFInitMediaTypeFromWaveFormatEx(type.Get(), format.Get(),
            sizeof(WAVEFORMATEX) + format.wave.Format.cbSize), L"Configure stream conversion format");
        UINT32 mask = 0;
        if (FAILED(type->GetUINT32(MF_MT_AUDIO_CHANNEL_MASK, &mask)) || mask == 0) {
            Check(type->SetUINT32(MF_MT_AUDIO_CHANNEL_MASK,
                format.wave.Format.nChannels == 1 ? SPEAKER_FRONT_CENTER : SPEAKER_FRONT_LEFT | SPEAKER_FRONT_RIGHT),
                L"Set audio channel layout");
        }
        return type;
    }

    void Feed()
    {
        ComPtr<IMFSample> sample;
        ComPtr<IMFMediaBuffer> buffer;
        Check(MFCreateSample(&sample), L"Allocate conversion input sample");
        Check(MFCreateMemoryBuffer(4096 * source_->format.Align(), &buffer), L"Allocate conversion input buffer");
        BYTE* data = nullptr;
        Check(buffer->Lock(&data, nullptr, nullptr), L"Lock audio conversion input");
        unsigned frames = 0;
        try {
            frames = source_->Read(data, 4096);
        }
        catch (...) {
            buffer->Unlock();
            throw;
        }
        Check(buffer->Unlock(), L"Unlock audio conversion input");
        bytesRead = source_->bytesRead;
        if (frames == 0) {
            Check(transform_->ProcessMessage(MFT_MESSAGE_NOTIFY_END_OF_STREAM, 0), L"Finish stream conversion input");
            Check(transform_->ProcessMessage(MFT_MESSAGE_COMMAND_DRAIN, 0), L"Drain stream conversion");
            draining_ = true;
            return;
        }
        Check(buffer->SetCurrentLength(frames * source_->format.Align()), L"Set conversion input length");
        Check(sample->AddBuffer(buffer.Get()), L"Attach conversion input buffer");
        Check(sample->SetSampleTime(static_cast<LONGLONG>(inputFrames_ * 10000000 / source_->format.Rate())), L"Timestamp conversion input");
        Check(sample->SetSampleDuration(static_cast<LONGLONG>(
            static_cast<uint64_t>(frames) * 10000000 / source_->format.Rate())), L"Set conversion input duration");
        Check(transform_->ProcessInput(0, sample.Get(), 0), L"Convert audio input");
        inputFrames_ += frames;
    }

public:
    ConvertedReader(std::unique_ptr<Reader> source, const Format& output) : source_(std::move(source))
    {
        format = output;
        duration = source_->duration;
        Check(CoCreateInstance(__uuidof(CResamplerMediaObject), nullptr, CLSCTX_INPROC_SERVER,
            IID_PPV_ARGS(&transform_)), L"Create Windows streaming audio converter");
        auto inputType = MediaType(source_->format);
        auto outputType = MediaType(output);
        Check(transform_->SetInputType(0, inputType.Get(), 0), L"Set audio converter input");
        Check(transform_->SetOutputType(0, outputType.Get(), 0), L"Set audio converter output");
        ComPtr<IWMResamplerProps> properties;
        Check(transform_.As(&properties), L"Configure audio converter quality");
        Check(properties->SetHalfFilterLength(60), L"Set high-quality playback conversion");
        unsigned inputs = source_->format.wave.Format.nChannels;
        unsigned outputs = format.wave.Format.nChannels;
        std::vector<float> matrix(inputs * outputs, 0);
        if (inputs == 1) {
            matrix[0] = 1;
            if (outputs > 1) matrix[1] = 1;
        }
        else if (outputs == 1) {
            matrix[0] = matrix[1] = 0.5f;
        }
        else {
            matrix[0] = 1;
            matrix[inputs + 1] = 1;
        }
        Check(properties->SetUserChannelMtx(matrix.data()), L"Preserve left/right playback channel mapping");
        MFT_OUTPUT_STREAM_INFO info{};
        Check(transform_->GetOutputStreamInfo(0, &info), L"Read audio converter buffer requirements");
        DWORD capacity = std::max<DWORD>(65536, info.cbSize);
        if (capacity > 1024 * 1024) throw Failure{E_OUTOFMEMORY, L"The audio converter requested an excessive buffer."};
        Check(MFCreateSample(&outputSample_), L"Allocate conversion output sample");
        Check(MFCreateAlignedMemoryBuffer(capacity, info.cbAlignment ? info.cbAlignment - 1 : 0, &outputBuffer_),
            L"Allocate conversion output buffer");
        Check(outputSample_->AddBuffer(outputBuffer_.Get()), L"Attach conversion output buffer");
        Check(transform_->ProcessMessage(MFT_MESSAGE_NOTIFY_BEGIN_STREAMING, 0), L"Start streaming conversion");
        Check(transform_->ProcessMessage(MFT_MESSAGE_NOTIFY_START_OF_STREAM, 0), L"Start audio conversion stream");
    }

    unsigned Read(BYTE* destination, unsigned frames) override
    {
        unsigned written = 0;
        while (written < frames) {
            if (consumed_ == pending_.size()) {
                pending_.clear();
                consumed_ = 0;
                Check(outputBuffer_->SetCurrentLength(0), L"Reset audio converter output");
                MFT_OUTPUT_DATA_BUFFER output{};
                output.pSample = outputSample_.Get();
                DWORD status = 0;
                HRESULT result = transform_->ProcessOutput(0, 1, &output, &status);
                if (output.pEvents) output.pEvents->Release();
                if (result == MF_E_TRANSFORM_NEED_MORE_INPUT) {
                    if (draining_) break;
                    Feed();
                    continue;
                }
                Check(result, L"Read converted audio output");
                BYTE* data = nullptr;
                DWORD length = 0;
                Check(outputBuffer_->Lock(&data, nullptr, &length), L"Lock converted audio output");
                if (length % format.Align() != 0) {
                    outputBuffer_->Unlock();
                    throw Failure{MF_E_INVALID_FILE_FORMAT, L"The audio converter returned incomplete sample frames."};
                }
                try {
                    pending_.assign(data, data + length);
                }
                catch (...) {
                    outputBuffer_->Unlock();
                    throw;
                }
                Check(outputBuffer_->Unlock(), L"Unlock converted audio output");
                if (pending_.empty()) throw Failure{MF_E_INVALID_FILE_FORMAT, L"The audio converter returned no output."};
            }
            unsigned count = std::min(frames - written, static_cast<unsigned>((pending_.size() - consumed_) / format.Align()));
            memcpy(destination + written * format.Align(), pending_.data() + consumed_, count * format.Align());
            written += count;
            consumed_ += count * format.Align();
        }
        return written;
    }

    double Seek(double seconds) override
    {
        Check(transform_->ProcessMessage(MFT_MESSAGE_COMMAND_FLUSH, 0), L"Flush playback conversion for seeking");
        Check(transform_->ProcessMessage(MFT_MESSAGE_NOTIFY_START_OF_STREAM, 0), L"Restart playback conversion after seeking");
        pending_.clear();
        consumed_ = 0;
        draining_ = false;
        inputFrames_ = 0;
        return source_->Seek(seconds);
    }
};

class BufferedReader final : public Reader {
    std::unique_ptr<Reader> source_;
    HANDLE wake_;
    std::mutex mutex_;
    std::condition_variable changed_;
    std::vector<BYTE> ring_;
    unsigned capacity_ = 0;
    unsigned head_ = 0;
    unsigned count_ = 0;
    bool stopping_ = false;
    bool ended_ = false;
    bool failed_ = false;
    Failure failure_{S_OK, L""};
    uint64_t seekRequested_ = 0;
    uint64_t seekCompleted_ = 0;
    double seekTarget_ = 0;
    double seekResult_ = 0;
    std::atomic<uint64_t> sourceBytes_{0};
    std::atomic<double> maxReadMs_{0};
    std::thread thread_;

    void Fail(Failure failure)
    {
        {
            std::lock_guard lock(mutex_);
            if (stopping_) return;
            failure_ = std::move(failure);
            failed_ = true;
        }
        changed_.notify_all();
        SetEvent(wake_);
    }

    void CheckFailure() const
    {
        if (failed_) throw failure_;
    }

    void Produce()
    {
        HRESULT apartment = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        if (FAILED(apartment)) {
            Fail(Failure{apartment, L"Could not initialize the audio decode-ahead COM apartment."});
            return;
        }
        DWORD task = 0;
        HANDLE scheduling = AvSetMmThreadCharacteristicsW(L"Audio", &task);
        try {
            std::vector<BYTE> scratch(4096 * format.Align());
            while (true) {
                std::unique_lock lock(mutex_);
                changed_.wait(lock, [this] {
                    return stopping_ || seekRequested_ != seekCompleted_ || (!ended_ && count_ < capacity_);
                });
                if (stopping_) break;
                uint64_t version = seekRequested_;
                if (version != seekCompleted_) {
                    double target = seekTarget_;
                    lock.unlock();
                    double result = source_->Seek(target);
                    lock.lock();
                    seekResult_ = result;
                    seekCompleted_ = version;
                    ended_ = false;
                    changed_.notify_all();
                    continue;
                }
                unsigned requested = std::min(4096u, capacity_ - count_);
                lock.unlock();
                const auto start = std::chrono::steady_clock::now();
                unsigned frames = source_->Read(scratch.data(), requested);
                double elapsed = std::chrono::duration<double, std::milli>(
                    std::chrono::steady_clock::now() - start).count();
                if (elapsed > maxReadMs_.load()) maxReadMs_ = elapsed;
                sourceBytes_ = source_->bytesRead;
                lock.lock();
                if (stopping_) break;
                if (version != seekRequested_) continue;
                if (frames > requested) throw Failure{E_UNEXPECTED, L"The audio decoder exceeded its requested frame count."};
                if (frames == 0) {
                    ended_ = true;
                }
                else {
                    unsigned tail = (head_ + count_) % capacity_;
                    unsigned first = std::min(frames, capacity_ - tail);
                    memcpy(ring_.data() + tail * format.Align(), scratch.data(), first * format.Align());
                    memcpy(ring_.data(), scratch.data() + first * format.Align(), (frames - first) * format.Align());
                    count_ += frames;
                }
                lock.unlock();
                changed_.notify_all();
                SetEvent(wake_);
            }
        }
        catch (const Failure& failure) {
            Fail(failure);
        }
        catch (const std::exception&) {
            Fail(Failure{E_FAIL, L"The audio decode-ahead worker encountered an allocation or runtime failure."});
        }
        if (scheduling) AvRevertMmThreadCharacteristics(scheduling);
        CoUninitialize();
    }

public:
    BufferedReader(std::unique_ptr<Reader> source, HANDLE wake, unsigned minimumFrames)
        : source_(std::move(source)), wake_(wake)
    {
        format = source_->format;
        duration = source_->duration;
        capacity_ = std::max(format.Rate(), minimumFrames);
        uint64_t bytes = static_cast<uint64_t>(capacity_) * format.Align();
        if (bytes == 0 || bytes > 16 * 1024 * 1024) {
            throw Failure{E_OUTOFMEMORY, L"The audio device requires an excessive decode-ahead buffer."};
        }
        ring_.resize(static_cast<size_t>(bytes));
        thread_ = std::thread([this] { Produce(); });
    }

    ~BufferedReader()
    {
        {
            std::lock_guard lock(mutex_);
            stopping_ = true;
        }
        changed_.notify_all();
        CancelSynchronousIo(thread_.native_handle());
        thread_.join();
    }

    void Prime(unsigned frames)
    {
        std::unique_lock lock(mutex_);
        changed_.wait(lock, [this, frames] {
            return count_ >= std::min(frames, capacity_) || ended_ || failed_ || stopping_;
        });
        CheckFailure();
        bytesRead = sourceBytes_.load();
    }

    unsigned Available()
    {
        std::lock_guard lock(mutex_);
        CheckFailure();
        return count_;
    }

    bool AtEnd()
    {
        std::lock_guard lock(mutex_);
        CheckFailure();
        return ended_ && count_ == 0;
    }

    double MaxReadMilliseconds() const { return maxReadMs_.load(); }

    unsigned Read(BYTE* destination, unsigned frames) override
    {
        std::unique_lock lock(mutex_);
        CheckFailure();
        unsigned count = std::min(frames, count_);
        unsigned first = std::min(count, capacity_ - head_);
        memcpy(destination, ring_.data() + head_ * format.Align(), first * format.Align());
        memcpy(destination + first * format.Align(), ring_.data(), (count - first) * format.Align());
        head_ = (head_ + count) % capacity_;
        count_ -= count;
        bytesRead = sourceBytes_.load();
        lock.unlock();
        changed_.notify_one();
        return count;
    }

    double Seek(double seconds) override
    {
        std::unique_lock lock(mutex_);
        CheckFailure();
        head_ = count_ = 0;
        seekTarget_ = seconds;
        uint64_t version = ++seekRequested_;
        changed_.notify_one();
        changed_.wait(lock, [this, version] { return seekCompleted_ >= version || failed_ || stopping_; });
        CheckFailure();
        return seekResult_;
    }
};

enum State : int { Closed, Opening, Playing, Paused, Stopped, Ended, Failed };

struct Snapshot {
    uint64_t request = 0;
    double duration = 0;
    double position = 0;
    uint64_t bytesRead = 0;
    uint64_t control = 0;
    int state = Closed;
    int error = 0;
    int rate = 0;
    int channels = 0;
    int bits = 0;
    double sourceMs = 0;
    double deviceMs = 0;
    double outputMs = 0;
    uint64_t underruns = 0;
    double bufferedMs = 0;
    double maxReadMs = 0;
    double deviceBufferMs = 0;
};

enum class Operation { Open, Close, Play, Pause, Stop, Seek, Volume, Exit };

struct Command {
    Operation operation;
    uint64_t request = 0;
    uint64_t control = 0;
    std::wstring path;
    int raw = 0;
    int rate = 0;
    int channels = 0;
    int bits = 0;
    double value = 0;
    bool autoPlay = true;
};

class Engine {
    Handle commandEvent_{CreateEventW(nullptr, FALSE, FALSE, nullptr)};
    Handle audioEvent_{CreateEventW(nullptr, FALSE, FALSE, nullptr)};
    std::mutex mutex_;
    std::deque<Command> commands_;
    Snapshot snapshot_;
    std::wstring error_;
    std::thread thread_;
    std::atomic<uint64_t> newest_{0};
    std::atomic<bool> exiting_{false};
    std::unique_ptr<BufferedReader> reader_;
    Format sourceFormat_;
    Format outputFormat_;
    std::wstring outputDevice_;
    ComPtr<IAudioClient> client_;
    ComPtr<IAudioRenderClient> render_;
    ComPtr<IAudioClock> clock_;
    ComPtr<IAudioStreamVolume> volume_;
    UINT32 bufferFrames_ = 0;
    UINT64 frequency_ = 1;
    double base_ = 0;
    double volumeValue_ = 0.75;
    bool eof_ = false;
    State state_ = Closed;
    uint64_t request_ = 0;
    uint64_t acknowledged_ = 0;
    uint64_t submittedFrames_ = 0;
    uint64_t underruns_ = 0;
    bool running_ = false;

    void Publish()
    {
        double position = base_;
        if (clock_) {
            UINT64 value = 0;
            Check(clock_->GetPosition(&value, nullptr), L"Read audio playback clock");
            position += static_cast<double>(value) / frequency_;
        }
        std::lock_guard lock(mutex_);
        snapshot_.request = request_;
        snapshot_.state = state_;
        snapshot_.position = reader_ && reader_->duration > 0 ? std::min(position, reader_->duration) : position;
        snapshot_.duration = reader_ ? reader_->duration : 0;
        snapshot_.bytesRead = reader_ ? reader_->bytesRead : 0;
        snapshot_.control = acknowledged_;
        snapshot_.rate = reader_ ? static_cast<int>(sourceFormat_.Rate()) : 0;
        snapshot_.channels = reader_ ? sourceFormat_.wave.Format.nChannels : 0;
        snapshot_.bits = reader_ ? sourceFormat_.wave.Format.wBitsPerSample : 0;
        snapshot_.underruns = underruns_;
        snapshot_.bufferedMs = reader_ ? 1000.0 * reader_->Available() / outputFormat_.Rate() : 0;
        snapshot_.maxReadMs = reader_ ? reader_->MaxReadMilliseconds() : 0;
        snapshot_.deviceBufferMs = client_ ? 1000.0 * bufferFrames_ / outputFormat_.Rate() : 0;
    }

    void Release()
    {
        if (client_) client_->Stop();
        volume_.Reset();
        clock_.Reset();
        render_.Reset();
        client_.Reset();
        reader_.reset();
        eof_ = false;
        base_ = 0;
        state_ = Closed;
        running_ = false;
        submittedFrames_ = 0;
    }

    void CloseSource()
    {
        if (client_) {
            Check(client_->Stop(), L"Stop the previous playback stream");
            Check(client_->Reset(), L"Reset the previous playback stream");
        }
        reader_.reset();
        eof_ = false;
        base_ = 0;
        state_ = Closed;
        running_ = false;
        submittedFrames_ = 0;
        underruns_ = 0;
    }

    void SetVolume()
    {
        if (!volume_ || !reader_) return;
        std::vector<float> values(outputFormat_.wave.Format.nChannels, static_cast<float>(volumeValue_));
        Check(volume_->SetAllVolumes(static_cast<UINT32>(values.size()), values.data()), L"Set playback volume");
    }

    void Fill()
    {
        UINT32 padding = 0;
        Check(client_->GetCurrentPadding(&padding), L"Read playback buffer");
        eof_ = reader_->AtEnd();
        bool restart = running_ && padding == 0 && submittedFrames_ > 0 && !eof_;
        if (restart) {
            ++underruns_;
            Check(client_->Stop(), L"Stop starved playback for rebuffering");
            running_ = false;
            Check(client_->Reset(), L"Reset starved playback buffer");
            base_ += static_cast<double>(submittedFrames_) / outputFormat_.Rate();
            submittedFrames_ = 0;
            reader_->Prime(bufferFrames_ * 2);
            eof_ = reader_->AtEnd();
        }
        if (!eof_ && padding < bufferFrames_) {
            UINT32 frames = std::min(bufferFrames_ - padding, reader_->Available());
            if (frames == 0) return;
            BYTE* destination = nullptr;
            Check(render_->GetBuffer(frames, &destination), L"Acquire playback buffer");
            unsigned read = 0;
            try {
                read = reader_->Read(destination, frames);
            }
            catch (...) {
                render_->ReleaseBuffer(0, 0);
                throw;
            }
            Check(render_->ReleaseBuffer(read, 0), L"Submit playback audio");
            submittedFrames_ += read;
            eof_ = reader_->AtEnd();
        }
        Check(client_->GetCurrentPadding(&padding), L"Read remaining playback audio");
        if (eof_ && padding == 0) {
            Check(client_->Stop(), L"Finish playback");
            running_ = false;
            state_ = Ended;
        }
        else if (restart) {
            Check(client_->Start(), L"Resume playback after rebuffering");
            running_ = true;
        }
    }

    void InitializeOutput()
    {
        ComPtr<IMMDeviceEnumerator> enumerator;
        Check(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&enumerator)), L"Find Windows audio device");
        ComPtr<IMMDevice> device;
        Check(enumerator->GetDefaultAudioEndpoint(eRender, eMultimedia, &device), L"Find default playback device");
        LPWSTR id = nullptr;
        Check(device->GetId(&id), L"Identify the playback device");
        std::unique_ptr<wchar_t, decltype(&CoTaskMemFree)> identity(id, CoTaskMemFree);
        std::wstring deviceId(identity.get());
        if (!client_ || outputDevice_ != deviceId) {
            volume_.Reset();
            clock_.Reset();
            render_.Reset();
            client_.Reset();
            Check(device->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, &client_), L"Open audio device");
            WAVEFORMATEX* mix = nullptr;
            Check(client_->GetMixFormat(&mix), L"Read audio device mix format");
            std::unique_ptr<WAVEFORMATEX, decltype(&CoTaskMemFree)> mixMemory(mix, CoTaskMemFree);
            unsigned size = sizeof(WAVEFORMATEX) + mix->cbSize;
            if (size > sizeof(outputFormat_.wave)) throw Failure{MF_E_INVALIDMEDIATYPE, L"The audio device mix format is unsupported."};
            outputFormat_ = Format{};
            memcpy(&outputFormat_.wave, mix, size);
            Check(client_->Initialize(AUDCLNT_SHAREMODE_SHARED,
                AUDCLNT_STREAMFLAGS_EVENTCALLBACK | AUDCLNT_STREAMFLAGS_NOPERSIST,
                2000000, 0, outputFormat_.Get(), nullptr), L"Initialize streaming audio output");
            Check(client_->SetEventHandle(audioEvent_), L"Set playback event");
            Check(client_->GetBufferSize(&bufferFrames_), L"Read playback buffer size");
            Check(client_->GetService(IID_PPV_ARGS(&render_)), L"Open streaming render buffer");
            Check(client_->GetService(IID_PPV_ARGS(&clock_)), L"Open audio playback clock");
            Check(client_->GetService(IID_PPV_ARGS(&volume_)), L"Open stream volume control");
            Check(clock_->GetFrequency(&frequency_), L"Read playback clock frequency");
            outputDevice_ = std::move(deviceId);
        }
    }

    void Open(const Command& command)
    {
        const auto start = std::chrono::steady_clock::now();
        request_ = command.request;
        CloseSource();
        state_ = Opening;
        {
            std::lock_guard lock(mutex_);
            error_.clear();
            snapshot_.error = 0;
        }
        Publish();
        std::unique_ptr<Reader> source;
        if (command.raw) {
            source = std::make_unique<PcmReader>(command.path.c_str(), true, command.rate, command.channels, command.bits);
        }
        else {
            const wchar_t* extension = wcsrchr(command.path.c_str(), L'.');
            if (extension && _wcsicmp(extension, L".wav") == 0) {
                try {
                    source = std::make_unique<PcmReader>(command.path.c_str(), false, 0, 0, 0);
                }
                catch (const UnsupportedWaveEncoding&) {
                    source = std::make_unique<MfReader>(command.path.c_str());
                }
            }
            else {
                source = std::make_unique<MfReader>(command.path.c_str());
            }
        }
        if (newest_ != request_ || exiting_) return;
        sourceFormat_ = source->format;
        const auto sourceReady = std::chrono::steady_clock::now();
        InitializeOutput();
        const auto deviceReady = std::chrono::steady_clock::now();
        if (memcmp(&outputFormat_.wave, &source->format.wave, sizeof(outputFormat_.wave)) != 0) {
            source = std::make_unique<ConvertedReader>(std::move(source), outputFormat_);
        }
        reader_ = std::make_unique<BufferedReader>(std::move(source), audioEvent_, bufferFrames_ * 2);
        reader_->Prime(bufferFrames_ * 2);
        if (newest_ != request_ || exiting_) return;
        volumeValue_ = command.value;
        acknowledged_ = 0;
        SetVolume();
        state_ = command.autoPlay ? Playing : Stopped;
        if (command.autoPlay) {
            Fill();
            if (state_ == Playing) {
                Check(client_->Start(), L"Start streaming playback");
                running_ = true;
            }
        }
        const auto outputReady = std::chrono::steady_clock::now();
        {
            std::lock_guard lock(mutex_);
            snapshot_.sourceMs = std::chrono::duration<double, std::milli>(sourceReady - start).count();
            snapshot_.deviceMs = std::chrono::duration<double, std::milli>(deviceReady - sourceReady).count();
            snapshot_.outputMs = std::chrono::duration<double, std::milli>(outputReady - deviceReady).count();
        }
        Publish();
    }

    void Apply(const Command& command)
    {
        if (command.operation == Operation::Open) {
            if (command.request == newest_) Open(command);
            return;
        }
        if (command.operation == Operation::Close) {
            request_ = command.request;
            CloseSource();
            acknowledged_ = 0;
            Publish();
            return;
        }
        if (command.request != request_ || !reader_) return;
        switch (command.operation) {
        case Operation::Volume:
            volumeValue_ = std::clamp(command.value, 0.0, 1.0);
            SetVolume();
            break;
        case Operation::Pause:
            if (state_ == Playing) {
                Check(client_->Stop(), L"Pause playback");
                running_ = false;
                state_ = Paused;
            }
            break;
        case Operation::Play:
            if (state_ != Playing) {
                state_ = Playing;
                reader_->Prime(bufferFrames_);
                Fill();
                if (state_ == Playing) {
                    Check(client_->Start(), L"Resume playback");
                    running_ = true;
                }
            }
            break;
        case Operation::Stop:
        case Operation::Seek: {
            bool resume = command.operation == Operation::Seek && state_ == Playing;
            Check(client_->Stop(), L"Stop playback for seeking");
            running_ = false;
            Check(client_->Reset(), L"Reset playback buffer");
            submittedFrames_ = 0;
            double target = command.operation == Operation::Stop ? 0 : std::max(0.0, command.value);
            if (reader_->duration > 0) target = std::min(target, std::max(0.0, reader_->duration - 0.001));
            base_ = reader_->Seek(target);
            eof_ = false;
            state_ = resume ? Playing : command.operation == Operation::Stop ? Stopped : Paused;
            if (resume) {
                reader_->Prime(bufferFrames_ * 2);
                Fill();
                if (state_ == Playing) {
                    Check(client_->Start(), L"Resume playback after seeking");
                    running_ = true;
                }
            }
            break;
        }
        default:
            break;
        }
        acknowledged_ = command.control;
        Publish();
    }

    void Report(const Failure& failure)
    {
        Release();
        state_ = Failed;
        Publish();
        std::lock_guard lock(mutex_);
        snapshot_.error = failure.code;
        error_ = failure.message;
    }

    void Work()
    {
        HRESULT initialized = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        if (FAILED(initialized)) {
            Report(Failure{initialized, L"Could not initialize the playback worker COM apartment."});
            return;
        }
        DWORD index = 0;
        HANDLE scheduling = AvSetMmThreadCharacteristicsW(L"Audio", &index);
        if (!scheduling || !AvSetMmThreadPriority(scheduling, AVRT_PRIORITY_HIGH)) {
            OutputDebugStringW(L"WPlayer: elevated MMCSS rendering priority is unavailable.\n");
        }
        bool mediaStarted = false;
        try {
            Check(MFStartup(MF_VERSION), L"Initialize native audio streaming (Windows N needs the Media Feature Pack)");
            mediaStarted = true;
            InitializeOutput();
            ComPtr<IMFTransform> preload;
            Check(CoCreateInstance(__uuidof(CResamplerMediaObject), nullptr, CLSCTX_INPROC_SERVER,
                IID_PPV_ARGS(&preload)), L"Initialize Windows streaming audio converter");
            state_ = Closed;
            Publish();
        }
        catch (const Failure& failure) {
            Report(failure);
        }
        catch (const std::exception&) {
            Report(Failure{E_FAIL, L"Native audio initialization encountered an allocation or runtime failure."});
        }
        HANDLE events[] = {commandEvent_, audioEvent_};
        std::deque<Command> pending;
        while (!exiting_) {
            DWORD wait = WaitForMultipleObjects(2, events, FALSE, INFINITE);
            try {
                if (wait == WAIT_FAILED) Check(HRESULT_FROM_WIN32(GetLastError()), L"Wait for playback work");
                {
                    std::lock_guard lock(mutex_);
                    pending.swap(commands_);
                }
                for (const auto& command : pending) {
                    if (exiting_) break;
                    try {
                        Apply(command);
                    }
                    catch (const Failure& failure) {
                        Report(failure);
                    }
                    catch (const std::exception&) {
                        Report(Failure{E_FAIL, L"The native audio command encountered an unexpected allocation or runtime failure."});
                    }
                }
                pending.clear();
                if (!exiting_ && state_ == Playing && newest_ == request_) {
                    Fill();
                    Publish();
                }
            }
            catch (const Failure& failure) {
                Report(failure);
            }
            catch (const std::exception&) {
                Report(Failure{E_FAIL, L"The native audio worker encountered an unexpected allocation or runtime failure."});
            }
        }
        Release();
        if (mediaStarted) MFShutdown();
        if (scheduling) AvRevertMmThreadCharacteristics(scheduling);
        CoUninitialize();
    }

public:
    Engine()
    {
        snapshot_.state = Opening;
        thread_ = std::thread([this] { Work(); });
    }
    ~Engine()
    {
        exiting_ = true;
        SetEvent(commandEvent_);
        thread_.join();
    }

    void Enqueue(Command command)
    {
        if (command.operation == Operation::Open || command.operation == Operation::Close) newest_ = command.request;
        {
            std::lock_guard lock(mutex_);
            commands_.push_back(std::move(command));
        }
        SetEvent(commandEvent_);
    }

    void Get(Snapshot& result, wchar_t* error, unsigned count)
    {
        std::lock_guard lock(mutex_);
        result = snapshot_;
        if (error && count > 0) wcsncpy_s(error, count, error_.c_str(), _TRUNCATE);
    }
};

}

#define API extern "C" __declspec(dllexport)

API HRESULT __cdecl WP_Create(void** result)
{
    if (!result) return E_POINTER;
    *result = nullptr;
    try {
        *result = new Engine();
        return S_OK;
    }
    catch (const Failure& failure) { return failure.code; }
    catch (const std::exception&) { return E_OUTOFMEMORY; }
}

API void __cdecl WP_Destroy(void* engine)
{
    delete static_cast<Engine*>(engine);
}

API HRESULT __cdecl WP_Open(void* engine, uint64_t request, const wchar_t* path,
    int raw, int rate, int channels, int bits, int autoPlay, double volume)
{
    if (!engine || !path) return E_INVALIDARG;
    try {
        Command command{Operation::Open};
        command.request = request;
        command.path = path;
        command.raw = raw;
        command.rate = rate;
        command.channels = channels;
        command.bits = bits;
        command.autoPlay = autoPlay != 0;
        command.value = volume;
        static_cast<Engine*>(engine)->Enqueue(std::move(command));
        return S_OK;
    }
    catch (const std::exception&) { return E_OUTOFMEMORY; }
}

API HRESULT __cdecl WP_Command(void* engine, uint64_t request, uint64_t control, int operation, double value)
{
    if (!engine || operation < static_cast<int>(Operation::Close) || operation > static_cast<int>(Operation::Volume)) return E_INVALIDARG;
    try {
        Command command{static_cast<Operation>(operation)};
        command.request = request;
        command.control = control;
        command.value = value;
        static_cast<Engine*>(engine)->Enqueue(std::move(command));
        return S_OK;
    }
    catch (const std::exception&) { return E_OUTOFMEMORY; }
}

API void __cdecl WP_GetState(void* engine, Snapshot* result, wchar_t* error, unsigned count)
{
    if (engine && result) static_cast<Engine*>(engine)->Get(*result, error, count);
}
