/************************************************************************
 *
 *  WPlayer - Library Model
 *
 *  FILE:      models.h
 *
 *  PURPOSE:   Tracks, playlists, player settings and the library store
 *             in %USERPROFILE%\.wplayer. Field names, enum numbering and
 *             the JSON layout are those of 1.x (Models.cs, WindowLayout.cs,
 *             LibraryStore.cs), so 1.x and 2.0 read each other's files.
 *
 *  Update:    2026.11 Native Win32 port (2.0.0)
 *
 ************************************************************************/

#pragma once

#include "formatprobe.h"
#include "json.h"
#include "util.h"

#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace wplayer {

// ===================== Enumerations =======================

// Numeric values are persisted; never reorder.
enum class PlaybackMode { InOrder, ListLoop, Shuffle, Random, RepeatOne, SingleFile };
enum class AppTheme { System, Light, Dark };
enum class AccentScheme { Blue, Green, Red, Purple, Grey };

// ===================== Tracks and playlists =======================

struct Track {
  GUID id = NewGuid();
  std::wstring filePath;
  std::wstring title;
  std::wstring artist;
  std::wstring album;
  double durationSeconds = 0;
  int sampleRate = 0;
  int channels = 0;
  int bitsPerSample = 0;
  long long size = 0;

  // Runtime state, never persisted.
  int sequence = 0;
  std::wstring issue;
  bool isPlaying = false;

  std::wstring FileName() const { return wplayer::FileName(filePath); }
  std::wstring Format() const;
  bool IsRaw() const;
  std::wstring DurationText() const;
};

using TrackPtr = std::shared_ptr<Track>;

struct Playlist {
  GUID id = NewGuid();
  std::wstring name;
  std::vector<TrackPtr> tracks;

  void Renumber();
  std::wstring Summary() const;
  TrackPtr Find(const GUID& track) const;
  int IndexOf(const GUID& track) const;
};

using PlaylistPtr = std::shared_ptr<Playlist>;

// ===================== Settings =======================

// The last selected track of a playlist and, if it was playing, where playback stopped.
struct PlaylistMemory {
  GUID playlist{};
  GUID track{};
  double position = 0;
};

// Left/Top/Width/Height are the GetWindowPlacement normal rectangle in
// pixels; PlaylistWidth is in WPF device-independent units (1/96 inch).
struct WindowLayout {
  int left = 0;
  int top = 0;
  int width = 0;
  int height = 0;
  bool maximized = false;
  double playlistWidth = 235;
  double filePanelFraction = 0.6;

  void Validate() const;
};

struct PlayerSettings {
  static constexpr size_t MaxPlaylistMemory = 200;

  int rawSampleRate = 16000;
  int rawChannels = 1;
  int rawBitsPerSample = 16;
  double volume = 0.75;
  PlaybackMode mode = PlaybackMode::InOrder;
  std::optional<GUID> selectedPlaylist;
  std::optional<GUID> lastPlayedPlaylist;
  std::optional<GUID> lastPlayedTrack;
  std::vector<GUID> playlistOrder;
  std::wstring winsapPath;
  AppTheme theme = AppTheme::System;
  AccentScheme accent = AccentScheme::Blue;
  bool infoExpanded = true;
  bool showLyrics = true;
  // Opt-in NetEase Cloud Music lyrics search (unofficial web API).
  bool netEaseLyrics = false;
  std::optional<WindowLayout> layout;
  std::vector<PlaylistMemory> playlistMemory;
  // Absent (or unreadable) until the first probe; see FormatProbe.
  std::optional<FormatCapabilities> formatCapabilities;
  // Members written by a newer version; kept and written back unchanged.
  std::vector<std::pair<std::wstring, json::Value>> unknown;

  const PlaylistMemory* Recall(const GUID& playlist) const;
  void Remember(const GUID& playlist, const GUID& track, double position = 0);
  void Forget(const GUID& playlist);
  void Validate();
};

// ===================== File types =======================

namespace AudioFiles {
bool IsRaw(std::wstring_view path);
// The gate for adding files: the detected types (the baseline until SetSupported).
bool IsSupported(std::wstring_view path);
void SetSupported(const std::vector<std::wstring>& extensions);
std::vector<std::wstring> Supported();
// The detected types as a COMDLG_FILTERSPEC pattern, e.g. "*.flac;*.mp3".
std::wstring SupportedPatterns();
// The baseline or any probe candidate: what a saved playlist may hold,
// whatever this machine detects now.
bool IsKnown(std::wstring_view path);
// The common-dialog filter of 1.x, as a COMDLG_FILTERSPEC pattern; the
// static baseline that is always supported.
inline constexpr const wchar_t* Patterns = L"*.raw;*.pcm;*.wav;*.mp3;*.wma";
} // namespace AudioFiles

// "m:ss", or "h:mm:ss" from one hour, as 1.x's TimeText.Format.
std::wstring TimeText(double seconds);

// ===================== Library store =======================

class LibraryStore {
public:
  explicit LibraryStore(const std::wstring& root);

  // %USERPROFILE%\.wplayer. The environment variable is read first so a
  // test run can be pointed at an isolated profile; in a normal session it
  // equals the known-folder path that 1.x used.
  static std::wstring DefaultRoot();

  const std::wstring& Root() const { return root; }
  std::vector<std::wstring>& Warnings() { return warnings; }

  std::vector<PlaylistPtr> LoadPlaylists(const std::vector<GUID>* order = nullptr);
  PlayerSettings LoadSettings();
  void Save(const Playlist& playlist);
  void SaveSettings(PlayerSettings& settings);
  void Delete(const Playlist& playlist);
  std::wstring PlaylistPath(const GUID& id) const;

  // Exposed for the format tests.
  static std::string SerializePlaylist(const Playlist& playlist);
  static Playlist ParsePlaylist(const std::string& utf8);
  static std::string SerializeSettings(const PlayerSettings& settings);
  static PlayerSettings ParseSettings(const std::string& utf8);

private:
  std::wstring root;
  std::vector<std::wstring> warnings;
};

} // namespace wplayer
