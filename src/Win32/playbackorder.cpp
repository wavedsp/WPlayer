/************************************************************************
 *
 *  WPlayer - Playback Order
 *
 *  FILE:      playbackorder.cpp
 *
 *  PURPOSE:   See playbackorder.h. Shuffle visits every track once per
 *             cycle without repeating across a cycle boundary; Random never
 *             repeats immediately when another track exists; walking back
 *             and forward replays the actual history.
 *
 *  Update:    2026.11 Native Win32 port (2.0.0)
 *
 ************************************************************************/

#include "playbackorder.h"

#include <algorithm>
#include <climits>

namespace wplayer {

static bool Contains(const std::vector<GUID>& list, const GUID& id)
{
  return std::find(list.begin(), list.end(), id) != list.end();
}

PlaybackOrder::PlaybackOrder(std::optional<unsigned> seed) : random(seed ? *seed : std::random_device()())
{
}

int PlaybackOrder::Random(int minimum, int maximumExclusive)
{
  return std::uniform_int_distribution<int>(minimum, maximumExclusive - 1)(random);
}

void PlaybackOrder::Reset()
{
  history.clear();
  shuffleBag.clear();
  historyIndex = -1;
  shuffleStarted = false;
}

void PlaybackOrder::Select(const GUID& id)
{
  if (historyIndex >= 0 && history[static_cast<size_t>(historyIndex)] == id) return;
  history.resize(static_cast<size_t>(historyIndex + 1));
  history.push_back(id);
  historyIndex = static_cast<int>(history.size()) - 1;
  const auto bagged = std::find(shuffleBag.begin(), shuffleBag.end(), id);
  if (bagged != shuffleBag.end()) shuffleBag.erase(bagged);
}

/*****************************************************************************
 * PlaybackOrder::Next
 *
 * ended is true when the current track finished by itself; only then do the
 * single-file modes and the end of an in-order list stop playback. A manual
 * Next always moves on.
 *
 *****************************************************************************/
std::optional<GUID> PlaybackOrder::Next(const std::vector<GUID>& tracks, std::optional<GUID> current, PlaybackMode playbackMode, bool ended)
{
  if (tracks.empty()) return std::nullopt;
  if (mode != playbackMode) {
    shuffleBag.clear();
    shuffleStarted = false;
    mode = playbackMode;
  }
  if (ended && playbackMode == PlaybackMode::SingleFile) return std::nullopt;
  if (ended && playbackMode == PlaybackMode::RepeatOne && current && Contains(tracks, *current)) return current;
  const bool historical = playbackMode == PlaybackMode::Shuffle || playbackMode == PlaybackMode::Random;
  if (historyIndex + 1 < static_cast<int>(history.size()) && historical) {
    while (++historyIndex < static_cast<int>(history.size())) {
      const GUID& forward = history[static_cast<size_t>(historyIndex)];
      if (Contains(tracks, forward)) return forward;
    }
    historyIndex = static_cast<int>(history.size()) - 1;
  }
  GUID next{};
  int index = -1;
  if (current) {
    const auto found = std::find(tracks.begin(), tracks.end(), *current);
    if (found != tracks.end()) index = static_cast<int>(found - tracks.begin());
  }
  if (playbackMode == PlaybackMode::Shuffle) {
    std::erase_if(shuffleBag, [&](const GUID& id) { return !Contains(tracks, id) || (current && id == *current); });
    if (shuffleBag.empty()) {
      // Random sort keys, as 1.x's OrderBy(_ => random.Next())
      std::vector<std::pair<int, GUID>> keyed;
      for (const GUID& id : tracks) {
        if (shuffleStarted || !current || id != *current) keyed.emplace_back(Random(0, INT_MAX), id);
      }
      std::stable_sort(keyed.begin(), keyed.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
      for (const auto& [key, id] : keyed) shuffleBag.push_back(id);
      shuffleStarted = true;
      if (shuffleBag.empty()) shuffleBag.push_back(tracks[0]);
      if (shuffleBag.size() > 1 && current && shuffleBag[0] == *current) {
        const int swap = Random(1, static_cast<int>(shuffleBag.size()));
        std::swap(shuffleBag[0], shuffleBag[static_cast<size_t>(swap)]);
      }
    }
    next = shuffleBag.front();
    shuffleBag.erase(shuffleBag.begin());
  } else if (playbackMode == PlaybackMode::Random) {
    std::vector<GUID> candidates;
    for (const GUID& id : tracks) {
      if (!current || id != *current) candidates.push_back(id);
    }
    next = candidates.empty() ? tracks[0] : candidates[static_cast<size_t>(Random(0, static_cast<int>(candidates.size())))];
  } else {
    if (index + 1 >= static_cast<int>(tracks.size())) {
      if (ended && (playbackMode == PlaybackMode::InOrder || playbackMode == PlaybackMode::RepeatOne)) return std::nullopt;
      index = -1;
    }
    next = tracks[static_cast<size_t>(index + 1)];
  }
  Select(next);
  return next;
}

std::optional<GUID> PlaybackOrder::Previous(const std::vector<GUID>& tracks, std::optional<GUID> current, PlaybackMode playbackMode)
{
  if (tracks.empty()) return std::nullopt;
  if (playbackMode == PlaybackMode::Shuffle || playbackMode == PlaybackMode::Random) {
    while (historyIndex > 0) {
      const GUID previous = history[static_cast<size_t>(--historyIndex)];
      if (Contains(tracks, previous)) return previous;
    }
    return current ? *current : tracks[0];
  }
  // A current track missing from the list counts as index -1, as List.IndexOf did
  int index = 0;
  if (current) {
    const auto found = std::find(tracks.begin(), tracks.end(), *current);
    index = found == tracks.end() ? -1 : static_cast<int>(found - tracks.begin());
  }
  const int count = static_cast<int>(tracks.size());
  const GUID result = tracks[static_cast<size_t>(((index - 1) % count + count) % count)];
  Select(result);
  return result;
}

} // namespace wplayer
