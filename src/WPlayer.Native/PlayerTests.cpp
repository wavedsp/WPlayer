#include "Player.cpp"
#include <iostream>
#include <stdexcept>

namespace {

void Require(bool value, const char* message)
{
    if (!value) throw std::runtime_error(message);
}

struct SlowState {
    std::atomic<bool> stalled{false};
    std::atomic<bool> inRead{false};
    std::atomic<bool> delayNext{false};
};

class SlowReader final : public Reader {
    std::shared_ptr<SlowState> state_;
    uint64_t frame_ = 0;
    bool fail_;
public:
    SlowReader(std::shared_ptr<SlowState> state, bool fail = false)
        : state_(std::move(state)), fail_(fail)
    {
        auto& f = format.wave.Format;
        f.wFormatTag = WAVE_FORMAT_PCM;
        f.nSamplesPerSec = 8000;
        f.nChannels = 2;
        f.wBitsPerSample = 32;
        f.nBlockAlign = 8;
        f.nAvgBytesPerSec = 64000;
        duration = 3;
    }

    unsigned Read(BYTE* destination, unsigned frames) override
    {
        if (fail_ && frame_ >= 4096) throw Failure{E_FAIL, L"Injected decoder failure."};
        if (state_->delayNext.exchange(false) || (frame_ >= 8000 && !state_->stalled.exchange(true))) {
            state_->inRead = true;
            Sleep(300);
            state_->inRead = false;
        }
        unsigned count = static_cast<unsigned>(std::min<uint64_t>(frames, 24000 - frame_));
        for (unsigned index = 0; index < count; ++index) {
            uint64_t tag = frame_ + index;
            memcpy(destination + index * 8, &tag, 8);
        }
        frame_ += count;
        bytesRead += count * 8;
        return count;
    }

    double Seek(double seconds) override
    {
        frame_ = static_cast<uint64_t>(seconds * 8000);
        return seconds;
    }
};

void CheckFrames(const BYTE* data, unsigned frames, uint64_t first)
{
    for (unsigned frame = 0; frame < frames; ++frame) {
        uint64_t actual = 0;
        memcpy(&actual, data + frame * 8, 8);
        Require(actual == first + frame, "Decode-ahead changed, duplicated, or skipped source frames.");
    }
}

void TestStallAndSeek()
{
    Handle event(CreateEventW(nullptr, FALSE, FALSE, nullptr));
    auto state = std::make_shared<SlowState>();
    BufferedReader reader(std::make_unique<SlowReader>(state), event, 0);
    reader.Prime(8000);
    BYTE frames[80 * 8]{};
    uint64_t position = 0;
    double slowestCopy = 0;
    while (position < 24000) {
        const auto start = std::chrono::steady_clock::now();
        unsigned count = reader.Read(frames, 80);
        double elapsed = std::chrono::duration<double, std::milli>(
            std::chrono::steady_clock::now() - start).count();
        slowestCopy = std::max(slowestCopy, elapsed);
        Require(count > 0, "A single 300 ms decode stall drained one second of read-ahead.");
        CheckFrames(frames, count, position);
        position += count;
        Require(reader.Available() <= 8000, "The read-ahead queue exceeded its fixed capacity.");
        Sleep(10);
    }
    reader.Prime(1);
    Require(reader.AtEnd(), "EOF was not delivered after draining buffered audio.");
    Require(state->stalled && reader.MaxReadMilliseconds() >= 250, "The injected decode stall did not occur.");
    Require(slowestCopy < 100, "The rendering-side copy waited for the decoder.");
    Require(reader.Seek(0.5) == 0.5, "Seek acknowledgement returned the wrong position.");
    reader.Prime(8000);
    state->delayNext = true;
    Require(reader.Read(frames, 80) == 80, "Unable to make space for an in-flight decode.");
    auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
    while (!state->inRead && std::chrono::steady_clock::now() < deadline) Sleep(1);
    Require(state->inRead, "The in-flight decode test did not start.");
    Require(reader.Seek(1.0) == 1.0, "Seek while decoding was not acknowledged.");
    reader.Prime(80);
    Require(reader.Read(frames, 80) == 80, "Seek did not produce audio.");
    CheckFrames(frames, 80, 8000);
    std::cout << "Decode-ahead: 300 ms producer stall, uninterrupted ordered frames, bounded queue, EOF, in-flight seek; max render copy "
              << slowestCopy << " ms.\n";
}

void TestFailureAndShutdown()
{
    Handle event(CreateEventW(nullptr, FALSE, FALSE, nullptr));
    auto start = std::chrono::steady_clock::now();
    {
        BufferedReader reader(std::make_unique<SlowReader>(std::make_shared<SlowState>()), event, 0);
        reader.Prime(8000);
    }
    Require(std::chrono::steady_clock::now() - start < std::chrono::seconds(1),
        "Closing a full decode-ahead queue deadlocked.");
    bool failed = false;
    try {
        BufferedReader reader(std::make_unique<SlowReader>(std::make_shared<SlowState>(), true), event, 0);
        reader.Prime(8000);
    }
    catch (const Failure& failure) {
        failed = failure.code == E_FAIL && failure.message == L"Injected decoder failure.";
    }
    Require(failed, "A background decoder failure was hidden or deadlocked the reader.");
    std::cout << "Decode-ahead: decoder errors surface; full-queue shutdown completes.\n";
}

}

int main()
{
    try {
        TestStallAndSeek();
        TestFailureAndShutdown();
        return 0;
    }
    catch (const Failure& failure) {
        std::wcerr << failure.message << L"\n";
        return 1;
    }
    catch (const std::exception& failure) {
        std::cerr << failure.what() << "\n";
        return 1;
    }
}
