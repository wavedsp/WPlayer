/************************************************************************
 *
 *  WPlayer - Lyrics
 *
 *  FILE:      lyrics.h
 *
 *  PURPOSE:   Reads .lrc sidecars (UTF-8 or BOM-marked UTF-16) and the
 *             embedded MP3/WMA lyrics exposed by the Windows property
 *             system, and parses timed or plain LRC text. A port of
 *             Lyrics.cs with the same limits and messages.
 *
 *  Update:    2026.11 Native Win32 port (2.0.0)
 *
 ************************************************************************/

#pragma once

#include "util.h"

#include <optional>
#include <string>
#include <vector>

namespace wplayer {

struct LyricLine {
  std::optional<double> seconds;
  std::wstring text;
};

struct LyricsDocument {
  std::vector<LyricLine> lines;
  std::wstring source;
  std::wstring warning;

  bool IsTimed() const;
  // The last line starting at or before seconds, or -1.
  int FindLine(double seconds) const;
};

namespace Lyrics {
inline constexpr size_t MaximumBytes = 2 * 1024 * 1024;
inline constexpr size_t MaximumLines = 10000;

// Throws AppError(InvalidData) for malformed text.
LyricsDocument Parse(std::wstring_view text, std::wstring source = L"");
// Strict decoding of sidecar bytes: a UTF-16 BOM selects UTF-16, otherwise UTF-8.
std::wstring Decode(const std::string& bytes);
// Worker-thread load. Read and format errors become the document's warning;
// cancellation throws Cancelled.
LyricsDocument Load(const std::wstring& path, const CancelToken& cancel);
// System.Music.Lyrics through the shell property store ("" when absent).
std::wstring ReadEmbedded(const std::wstring& path);
} // namespace Lyrics

} // namespace wplayer
