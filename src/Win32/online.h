/************************************************************************
 *
 *  WPlayer - Online song properties
 *
 *  FILE:      online.h
 *
 *  PURPOSE:   The 1.x OnlineSongs: LRCLIB search for candidate metadata and
 *             lyrics, MusicBrainz plus Cover Art Archive for front covers,
 *             and the normalized-name matching rules that decide which
 *             candidates may be applied without review.
 *
 *  Update:    2026.11 Native Win32 port (2.0.0)
 *
 ************************************************************************/

#pragma once

#include "models.h"

#include <atomic>
#include <exception>
#include <optional>
#include <string>
#include <vector>

namespace wplayer {

// A request that ran past its 20 second budget, as opposed to a user cancel.
struct TimedOut : std::exception {
  const char* what() const noexcept override { return "timed out"; }
};

struct SongQuery {
  std::wstring title;
  std::wstring artist;
  std::wstring album;
  double duration = 0;

  // Untagged files fall back to "Artist - Title" file names without track numbers.
  static SongQuery FromTrack(const Track& track);
};

struct SongCandidate {
  long long id = 0;
  std::wstring title;
  std::wstring artist;
  std::wstring album;
  double duration = 0;
  std::wstring syncedLyrics;
  std::wstring plainLyrics;
  bool instrumental = false;
  // Found through the optional NetEase Cloud Music search instead of LRCLIB.
  bool netEase = false;

  std::wstring Description() const;
  const std::wstring& LyricsText() const { return syncedLyrics.empty() ? plainLyrics : syncedLyrics; }
};

struct SongMatch {
  SongCandidate song;
  double score = 0;

  std::wstring Description() const;
};

namespace SongMatching {
// NFKC, letters and digits only, lower case.
std::wstring Normalize(std::wstring_view value);
// Artist credits split on the usual separators, normalized and sorted.
std::wstring Artists(std::wstring_view value);
double Similarity(std::wstring_view left, std::wstring_view right);
std::vector<SongMatch> Rank(const SongQuery& query, const std::vector<SongCandidate>& candidates);
// The single candidate safe to apply without review, if any.
std::optional<SongCandidate> Automatic(const SongQuery& query, const std::vector<SongMatch>& matches);
} // namespace SongMatching

class SongLookup {
public:
  virtual ~SongLookup() = default;
  // Worker thread. Throws AppError, Cancelled or TimedOut.
  virtual std::vector<SongMatch> Search(const SongQuery& query, const CancelToken& cancel) = 0;
  // Front-cover bytes for an exact album and artist release, or nothing.
  virtual std::optional<std::string> GetCover(const SongCandidate& song, const CancelToken& cancel) = 0;
  // The services that receive the song names, for the privacy notes.
  virtual std::wstring Providers() const { return L"LRCLIB"; }
};

// HTTPS through WinHTTP only, without automatic redirects, size-bounded,
// cancellable, and with MusicBrainz requests at least 1.1 s apart.
// NetEase Cloud Music is searched alongside LRCLIB only when enabled.
class OnlineSongLookup : public SongLookup {
public:
  std::vector<SongMatch> Search(const SongQuery& query, const CancelToken& cancel) override;
  std::optional<std::string> GetCover(const SongCandidate& song, const CancelToken& cancel) override;
  std::wstring Providers() const override;
  void SetNetEase(bool enabled) { netEase = enabled; }

private:
  std::vector<SongCandidate> SearchNetEase(const SongQuery& query, const CancelToken& cancel);

  std::atomic<bool> netEase{ false };
};

namespace OnlineSongs {
// Response parsing and request building, exposed for the tests.
std::vector<SongCandidate> ParseSearch(const std::string& utf8);
std::wstring SearchUrl(const SongQuery& query);
// NetEase's unofficial, undocumented web endpoints; they may change at any time.
std::wstring NetEaseSearchUrl(const SongQuery& query);
std::vector<SongCandidate> ParseNetEaseSearch(const std::string& utf8);
std::wstring NetEaseLyricUrl(long long id);
// Fills the lyrics of a NetEase candidate from its lyric response.
void ParseNetEaseLyric(const std::string& utf8, SongCandidate& song);
std::wstring EscapeData(std::wstring_view text);
// Release IDs whose title and credited artists match the song exactly (normalized).
std::vector<std::wstring> MatchingReleases(const std::string& utf8, const SongCandidate& song);
bool Allowed(std::wstring_view url, bool artwork);
} // namespace OnlineSongs

} // namespace wplayer
