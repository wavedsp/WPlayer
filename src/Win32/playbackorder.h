/************************************************************************
 *
 *  WPlayer - Playback Order
 *
 *  FILE:      playbackorder.h
 *
 *  PURPOSE:   Chooses the next and previous track for the six playback
 *             modes, keeping listening history for Shuffle and Random.
 *             A port of PlaybackOrder.cs.
 *
 *  Update:    2026.11 Native Win32 port (2.0.0)
 *
 ************************************************************************/

#pragma once

#include "models.h"

#include <optional>
#include <random>
#include <vector>

namespace wplayer {

class PlaybackOrder {
public:
  // A fixed seed makes the sequence reproducible for tests.
  explicit PlaybackOrder(std::optional<unsigned> seed = std::nullopt);

  void Reset();
  void Select(const GUID& id);
  std::optional<GUID> Next(const std::vector<GUID>& tracks, std::optional<GUID> current, PlaybackMode playbackMode, bool ended = false);
  std::optional<GUID> Previous(const std::vector<GUID>& tracks, std::optional<GUID> current, PlaybackMode playbackMode);

private:
  int Random(int minimum, int maximumExclusive);

  std::mt19937 random;
  std::vector<GUID> history;
  std::vector<GUID> shuffleBag;
  int historyIndex = -1;
  PlaybackMode mode = PlaybackMode::InOrder;
  bool shuffleStarted = false;
};

} // namespace wplayer
