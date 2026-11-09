/************************************************************************
 *
 *  WPlayer - Audio Engine Interface
 *
 *  FILE:      engine.h
 *
 *  PURPOSE:   Declarations of the C interface of the native streaming
 *             engine (src\WPlayer.Native\Player.cpp), which 1.x loaded
 *             through P/Invoke and 2.0 links directly. EngineSnapshot
 *             mirrors the engine's Snapshot field for field.
 *
 *  Update:    2026.11 Native Win32 port (2.0.0)
 *
 ************************************************************************/

#pragma once

#include <windows.h>
#include <cstdint>

namespace wplayer {

enum class EngineOperation : int { Open, Close, Play, Pause, Stop, Seek, Volume };
enum class EngineState : int { Closed, Opening, Playing, Paused, Stopped, Ended, Failed };

struct EngineSnapshot {
  uint64_t request = 0;
  double duration = 0;
  double position = 0;
  uint64_t bytesRead = 0;
  uint64_t control = 0;
  int state = 0;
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

} // namespace wplayer

extern "C" {
HRESULT __cdecl WP_Create(void** result);
void __cdecl WP_Destroy(void* engine);
HRESULT __cdecl WP_Open(void* engine, uint64_t request, const wchar_t* path, int raw, int rate, int channels, int bits,
  int autoPlay, double volume);
HRESULT __cdecl WP_Command(void* engine, uint64_t request, uint64_t control, int operation, double value);
void __cdecl WP_GetState(void* engine, wplayer::EngineSnapshot* result, wchar_t* error, unsigned count);
}
