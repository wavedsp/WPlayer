/************************************************************************
 *
 *  WPlayer - Dialogs
 *
 *  FILE:      dialogs.h
 *
 *  PURPOSE:   The modal windows of 1.x: Rename playlist, New playlist,
 *             Settings, Edit file properties, Fetch property and Fetch
 *             playlist properties, plus the common file pickers. Each is
 *             a themed painted window hosting native edit boxes, run in
 *             its own loop with the owner disabled, like ShowDialog.
 *
 *  Update:    2026.11 Native Win32 port (2.0.0)
 *
 ************************************************************************/

#pragma once

#include "async.h"
#include "editor.h"
#include "models.h"
#include "online.h"

#include <windows.h>

#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace wplayer::Dialogs {

// Common item dialog; empty when cancelled.
std::vector<std::wstring> PickFiles(HWND owner, const wchar_t* title, const wchar_t* filterName,
  const wchar_t* pattern, bool multiple);
inline std::vector<std::wstring> PickAudioFiles(HWND owner, const wchar_t* title)
{
  const std::wstring patterns = AudioFiles::SupportedPatterns();
  const std::wstring name = L"Audio files (" + patterns + L")";
  return PickFiles(owner, title, name.c_str(), patterns.c_str(), true);
}

// The trimmed new name, or nothing when cancelled.
std::optional<std::wstring> RenamePlaylist(HWND owner, const std::wstring& current);

struct NewPlaylist {
  std::wstring name;
  std::vector<TrackPtr> tracks;
};
std::optional<NewPlaylist> CreatePlaylist(HWND owner, const PlayerSettings& settings, const std::vector<std::wstring>& existingNames);

struct SettingsChoice {
  int sampleRate = 0;
  int channels = 0;
  int bits = 0;
  std::wstring winsapPath;
  AppTheme theme = AppTheme::System;
  AccentScheme accent = AccentScheme::Blue;
  bool netEaseLyrics = false;
};
std::optional<SettingsChoice> EditSettings(HWND owner, const PlayerSettings& settings);

using ApplyEdit = std::function<Task(MetadataEdit, CancelToken)>;
using ApplyTrackEdit = std::function<Task(TrackPtr, MetadataEdit, CancelToken)>;

// True when the edit was saved.
bool EditFileProperties(HWND owner, const std::vector<TrackPtr>& tracks, bool closesPlayback, ApplyEdit apply);
bool FetchProperty(HWND owner, const TrackPtr& track, SongLookup& lookup, ApplyEdit apply);
void FetchPlaylist(HWND owner, const std::vector<TrackPtr>& tracks, SongLookup& lookup, ApplyTrackEdit apply);

} // namespace wplayer::Dialogs
