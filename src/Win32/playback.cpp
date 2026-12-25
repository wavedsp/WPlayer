/************************************************************************
 *
 *  WPlayer - Playback Service
 *
 *  FILE:      playback.cpp
 *
 *  PURPOSE:   See playback.h. Every Open and Close starts a new request;
 *             every transport command within it increments control. A
 *             snapshot is applied only when it answers the current request
 *             and the latest command, so a late report from a previous
 *             file can never overwrite the state of the current one.
 *
 *  Update:    2026.11 Native Win32 port (2.0.0)
 *
 ************************************************************************/

#include "playback.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>

namespace wplayer {

namespace {

// The services with a running poll timer on this thread.
thread_local std::vector<PlaybackService*> polled;

std::wstring HResultText(HRESULT hr)
{
  wchar_t code[16];
  swprintf_s(code, L"0x%08X", static_cast<unsigned>(hr));
  const std::wstring message = Trim(SystemMessage(static_cast<DWORD>(hr)));
  return message.empty() ? std::wstring(L"Error HRESULT ") + code + L" has been returned." : message;
}

} // namespace

// ===================== Lifetime =======================

/*****************************************************************************
 * PlaybackService::PlaybackService
 *
 * Creating the engine starts audio endpoint preparation on its own thread;
 * the poll timer notices when that has finished, so the window can paint
 * without waiting for the audio device.
 *
 *****************************************************************************/
PlaybackService::PlaybackService()
{
  const HRESULT created = WP_Create(&engine);
  if (FAILED(created)) {
    engine = nullptr;
    initializationError = HResultText(created);
    initialized = true;
    return;
  }
  StartTimer();
}

PlaybackService::~PlaybackService()
{
  onChanged = nullptr;
  onEnded = nullptr;
  onFailed = nullptr;
  onWarning = nullptr;
  onInitialized = nullptr;
  Close();
  initialized = true;
  StopTimer();
  void* const released = std::exchange(engine, nullptr);
  if (!released) return;
  if (releaseInBackground) {
    try {
      std::thread([released] { WP_Destroy(released); }).detach();
      return;
    }
    catch (const std::system_error&) {
      // No thread to be had; wait for the engine here.
    }
  }
  WP_Destroy(released);
}

void CALLBACK PlaybackService::TimerProc(HWND, UINT, UINT_PTR id, DWORD)
{
  const auto owner = std::find_if(polled.begin(), polled.end(), [id](const PlaybackService* service) { return service->timer == id; });
  if (owner != polled.end()) (*owner)->Poll();
}

void PlaybackService::StartTimer()
{
  if (timer) return;
  timer = SetTimer(nullptr, 0, 15, TimerProc);
  if (timer) polled.push_back(this);
}

void PlaybackService::StopTimer()
{
  if (!timer) return;
  KillTimer(nullptr, timer);
  timer = 0;
  std::erase(polled, this);
}

void PlaybackService::Raise(const std::function<void()>& handler)
{
  if (handler) handler();
}

EngineSnapshot PlaybackService::Snapshot(std::wstring& error)
{
  EngineSnapshot snapshot{};
  wchar_t buffer[1024]{};
  WP_GetState(engine, &snapshot, buffer, static_cast<unsigned>(std::size(buffer)));
  error = buffer;
  return snapshot;
}

// ===================== Commands =======================

void PlaybackService::Open(TrackPtr track, const PlayerSettings& settings, bool autoPlay, std::function<void()> opened)
{
  Close();
  current = std::move(track);
  opening = true;
  lastState = EngineState::Opening;
  openedCallback = std::move(opened);
  openPending = true;
  pendingAutoPlay = autoPlay;
  pendingRate = settings.rawSampleRate;
  pendingChannels = settings.rawChannels;
  pendingBits = settings.rawBitsPerSample;
  Raise(onChanged);
  // Until the endpoint is ready the request waits; Poll starts it then
  if (initialized) StartOpen();
}

void PlaybackService::StartOpen()
{
  if (!openPending || !current) return;
  openPending = false;
  if (!engine) {
    ReportFailure(initializationError.value_or(L"The native audio engine is unavailable."));
    return;
  }
  const HRESULT result = WP_Open(engine, request, current->filePath.c_str(), current->IsRaw() ? 1 : 0,
    pendingRate, pendingChannels, pendingBits, pendingAutoPlay ? 1 : 0, volume);
  if (FAILED(result)) {
    ReportFailure(HResultText(result));
    return;
  }
  StartTimer();
}

void PlaybackService::Toggle()
{
  if (!current || opening) return;
  const bool sent = Send(playing ? EngineOperation::Pause : EngineOperation::Play);
  if (!sent) return;
  playing = !playing;
  current->isPlaying = playing;
  Raise(onChanged);
}

void PlaybackService::Seek(double seconds)
{
  if (!current || opening || duration <= 0 || !std::isfinite(seconds)) return;
  const double target = std::clamp(seconds, 0.0, std::max(0.0, duration - 0.001));
  const bool sent = Send(EngineOperation::Seek, target);
  if (!sent) return;
  position = target;
  Raise(onChanged);
}

void PlaybackService::Stop()
{
  if (opening) {
    Close();
    return;
  }
  if (!current) return;
  const bool sent = Send(EngineOperation::Stop);
  if (!sent) return;
  playing = false;
  current->isPlaying = false;
  position = 0;
  Raise(onChanged);
}

void PlaybackService::SetVolume(double value)
{
  if (!std::isfinite(value)) throw AppError(L"The volume must be a finite number.", AppError::Kind::Argument);
  volume = std::clamp(value, 0.0, 1.0);
  if (current && !opening) Send(EngineOperation::Volume, volume);
}

bool PlaybackService::Send(EngineOperation operation, double value)
{
  if (!engine) return false;
  const HRESULT result = WP_Command(engine, request, ++control, static_cast<int>(operation), value);
  if (FAILED(result)) {
    ReportFailure(HResultText(result));
    return false;
  }
  pendingCommand = true;
  return true;
}

void PlaybackService::FinishOpening()
{
  auto callback = std::move(openedCallback);
  openedCallback = nullptr;
  if (callback) callback();
}

void PlaybackService::ReportFailure(const std::wstring& message)
{
  TrackPtr track = current;
  Close();
  if (track) track->issue = message;
  if (onFailed) onFailed((track ? track->FileName() : L"") + L": " + message);
}

void PlaybackService::Close()
{
  if (initialized) StopTimer();
  ++request;
  control = 0;
  if (engine) WP_Command(engine, request, control, static_cast<int>(EngineOperation::Close), 0);
  openPending = false;
  if (current) current->isPlaying = false;
  current.reset();
  playing = false;
  opening = false;
  duration = position = 0;
  underruns = 0;
  pendingCommand = false;
  lastState = EngineState::Closed;
  FinishOpening();
  Raise(onChanged);
}

/*****************************************************************************
 * PlaybackService::CloseAndWait
 *
 * The engine releases the file on its worker after acknowledging Close for
 * this request; editing must not start before that, or the rename and
 * replace steps would hit a sharing violation.
 *
 *****************************************************************************/
Task PlaybackService::CloseAndWait()
{
  Close();
  const uint64_t closing = request;
  while (!initialized) co_await Background([] { Sleep(15); });
  if (!engine || initializationError) co_return;
  const auto start = std::chrono::steady_clock::now();
  for (;;) {
    if (request != closing) throw AppError(L"Playback changed while closing the file.");
    std::wstring error;
    const EngineSnapshot snapshot = Snapshot(error);
    if (snapshot.request == closing && snapshot.state == static_cast<int>(EngineState::Closed)) co_return;
    if (snapshot.state == static_cast<int>(EngineState::Failed)) throw AppError(error);
    if (std::chrono::steady_clock::now() - start > std::chrono::seconds(5)) {
      throw AppError(L"The audio engine did not release the file in time. Please try again.");
    }
    co_await Background([] { Sleep(15); });
  }
}

// ===================== Polling =======================

void PlaybackService::Poll()
{
  if (!engine) return;
  std::wstring error;
  const EngineSnapshot snapshot = Snapshot(error);
  const auto state = static_cast<EngineState>(snapshot.state);
  if (!initialized) {
    if (state == EngineState::Opening) return;
    if (state == EngineState::Failed) {
      wchar_t code[64];
      swprintf_s(code, L"Audio initialization failed (0x%08X).", static_cast<unsigned>(snapshot.error));
      initializationError = error.empty() ? std::wstring(code) : error;
    }
    initialized = true;
    if (!current) StopTimer();
    Raise(onInitialized);
    StartOpen();
    return;
  }
  if (!current) return;
  TrackPtr track = current;
  if (snapshot.request != request && !(snapshot.request == 0 && state == EngineState::Failed)) return;
  if (state == EngineState::Failed) {
    wchar_t code[64];
    swprintf_s(code, L"Native playback failed (0x%08X).", static_cast<unsigned>(snapshot.error));
    ReportFailure(error.empty() ? std::wstring(code) : error);
    return;
  }
  if (snapshot.control < control) return;
  pendingCommand = false;
  if (state == EngineState::Opening || state == EngineState::Closed) return;
  duration = snapshot.duration;
  position = snapshot.position;
  const bool underrun = snapshot.underruns > underruns;
  underruns = snapshot.underruns;
  playing = state == EngineState::Playing;
  track->isPlaying = playing;
  const bool opened = opening;
  opening = false;
  if (opened) {
    track->issue.clear();
    if (duration > 0) track->durationSeconds = duration;
    track->sampleRate = snapshot.rate;
    track->channels = snapshot.channels;
    if (track->IsRaw() || track->Format() == L"WAV") track->bitsPerSample = snapshot.bits;
    FinishOpening();
    Send(EngineOperation::Volume, volume);
  }
  const bool changed = opened || lastState != state;
  const bool ended = state == EngineState::Ended && lastState != EngineState::Ended;
  lastState = state;
  if (changed) Raise(onChanged);
  if (underrun && onWarning) {
    onWarning(L"Playback rebuffered after an audio underrun (" + std::to_wstring(underruns) + L"); no source samples were skipped.");
  }
  if (ended) Raise(onEnded);
}

} // namespace wplayer
