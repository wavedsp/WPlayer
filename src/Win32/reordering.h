/************************************************************************
 *
 *  WPlayer - Reordering
 *
 *  FILE:      reordering.h
 *
 *  PURPOSE:   Moves a dragged block of playlists or files to an insertion
 *             index. A port of Reordering.cs: the block keeps its order
 *             and lands where the insertion line was drawn.
 *
 *  Update:    2026.11 Native Win32 port (2.0.0)
 *
 ************************************************************************/

#pragma once

#include "util.h"

#include <algorithm>
#include <vector>

namespace wplayer::Reordering {

/*****************************************************************************
 * Move
 *
 * `insertion` counts positions in the original list, so the destination is
 * the number of unselected items in front of it. Validation mirrors 1.x:
 * a list that changed under the drag is refused rather than guessed at.
 *
 *****************************************************************************/
template <typename T>
std::vector<T> Move(const std::vector<T>& items, const std::vector<T>& moving, int insertion)
{
  const bool missing = std::any_of(moving.begin(), moving.end(),
    [&](const T& item) { return std::find(items.begin(), items.end(), item) == items.end(); });
  if (insertion < 0 || insertion > static_cast<int>(items.size()) || moving.empty() || missing) {
    throw AppError(L"The dragged items are no longer in this list.");
  }
  std::vector<T> block;
  std::vector<T> remaining;
  int destination = 0;
  for (size_t i = 0; i < items.size(); ++i) {
    const bool moved = std::find(moving.begin(), moving.end(), items[i]) != moving.end();
    if (moved) block.push_back(items[i]);
    else {
      remaining.push_back(items[i]);
      if (static_cast<int>(i) < insertion) ++destination;
    }
  }
  remaining.insert(remaining.begin() + destination, block.begin(), block.end());
  return remaining;
}

} // namespace wplayer::Reordering
