/************************************************************************
 *
 *  WPlayer - Playback Service
 *
 *  FILE:      playback.h
 *
 *  PURPOSE:   Drives the native streaming engine from the UI thread: it
 *             sends open/transport commands with request and control
 *             counters, polls snapshots every 15 ms, ignores stale state,
 *             and raises Changed, Ended, Failed and Warning. A port of
 *             PlaybackService.cs.
 *
 *  Update:    2026.11 Native Win32 port (2.0.0)
 *
 ************************************************************************/

#pragma once

#include "async.h"
#include "engine.h"
#include "models.h"

#include <functional>
#include <optional>
#include <string>

namespace wplayer {

class PlaybackService {
public:
  // Must be created on the UI thread; the poll timer runs on its message loop.
  // Several can exist, each with its own engine (the Lister plugin has one per window).
  PlaybackService();
  ~PlaybackService();
  PlaybackService(const PlaybackService&) = delete;
  PlaybackService& operator=(const PlaybackService&) = delete;

  // Opens track; opened runs once when it has opened, failed or was replaced.
  void Open(TrackPtr track, const PlayerSettings& settings, bool autoPlay = true, std::function<void()> opened = {});
  void Toggle();
  void Seek(double seconds);
  void Stop();
  void SetVolume(double volume);
  void Close();
  // Closes and waits until the engine has released the file, so the file
  // can be edited. Throws AppError after five seconds.
  Task CloseAndWait();

  const TrackPtr& Current() const { return current; }
  bool IsPlaying() const { return playing; }
  bool IsOpening() const { return opening; }
  double Duration() const { return duration; }
  double Position() const { return position; }
  double Volume() const { return volume; }
  bool IsInitialized() const { return initialized; }
  const std::optional<std::wstring>& InitializationError() const { return initializationError; }
  uint64_t Underruns() const { return underruns; }
  bool HasPendingCommand() const { return pendingCommand; }

  std::function<void()> onChanged;
  std::function<void()> onEnded;
  std::function<void(const std::wstring&)> onFailed;
  std::function<void(const std::wstring&)> onWarning;
  // Runs once the audio endpoint has been prepared (or failed to).
  std::function<void()> onInitialized;
  // Leaves the engine to a thread of its own when this object is destroyed, so a
  // slow device or network file cannot hold up the UI thread. The code must then
  // stay loaded, so a DLL has to be pinned.
  bool releaseInBackground = false;

private:
  static void CALLBACK TimerProc(HWND, UINT, UINT_PTR id, DWORD);
  void StartTimer();
  void StopTimer();
  void Poll();
  void StartOpen();
  bool Send(EngineOperation operation, double value = 0);
  void ReportFailure(const std::wstring& message);
  void FinishOpening();
  void Raise(const std::function<void()>& handler);
  EngineSnapshot Snapshot(std::wstring& error);

  void* engine = nullptr;
  UINT_PTR timer = 0;
  bool initialized = false;
  std::optional<std::wstring> initializationError;
  uint64_t request = 0;
  uint64_t control = 0;
  EngineState lastState = EngineState::Closed;
  TrackPtr current;
  bool playing = false;
  bool opening = false;
  bool openPending = false;
  bool pendingAutoPlay = true;
  int pendingRate = 0, pendingChannels = 0, pendingBits = 0;
  std::function<void()> openedCallback;
  double duration = 0;
  double position = 0;
  double volume = 0.75;
  uint64_t underruns = 0;
  bool pendingCommand = false;
};

} // namespace wplayer
