/************************************************************************
 *
 *  WPlayer - Track Import
 *
 *  FILE:      importer.h
 *
 *  PURPOSE:   Turns dropped or chosen paths into playlist tracks: format
 *             and duration from RAW settings or the WAV header, then
 *             title/artist/album and audio properties from the Windows
 *             property system, with TagLib supplying WAV tags. Ports of
 *             PcmWave.ReadMetadata and TrackImporter.cs.
 *
 *  Update:    2026.11 Native Win32 port (2.0.0)
 *
 ************************************************************************/

#pragma once

#include "models.h"

#include <string>
#include <vector>

namespace wplayer {

struct ImportResult {
  std::vector<TrackPtr> tracks;
  std::vector<std::wstring> warnings;
};

namespace PcmWave {
// Size, and for RAW/WAV the format and duration. Throws AppError(InvalidData).
void ReadMetadata(Track& track, const PlayerSettings& settings);
} // namespace PcmWave

namespace TrackImporter {
// Worker-thread import. existing holds the full paths already in the playlist
// (compared ignoring case); duplicates among paths are skipped too.
ImportResult Import(const std::vector<std::wstring>& paths, const std::vector<std::wstring>& existing,
  const PlayerSettings& settings, const CancelToken& cancel);
// Fills title/artist/album/duration/format from the property system.
void ReadShellMetadata(Track& track);
} // namespace TrackImporter

} // namespace wplayer
