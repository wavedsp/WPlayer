/************************************************************************
 *
 *  WPlayer - Main window
 *
 *  FILE:      mainwindow.h
 *
 *  PURPOSE:   1.x MainWindow: the menu, the playlist column, the file
 *             table, the folding information area with lyrics and the
 *             transport controls, plus every command behind them.
 *
 *  Update:    2026.11 Native Win32 port (2.0.0)
 *
 ************************************************************************/

#pragma once

#include "async.h"
#include "editor.h"
#include "filetable.h"
#include "lyrics.h"
#include "mainpanels.h"
#include "menubar.h"
#include "models.h"
#include "online.h"
#include "playback.h"
#include "playbackorder.h"

#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace wplayer {

// A window-wide key resolved before TranslateMessage; `command` 0 means
// "swallow the key".
struct KeyCommand {
  UINT command = 0;
  int menuIndex = -1;
};

class MainWindow {
public:
  explicit MainWindow(LibraryStore& store);
  ~MainWindow();
  MainWindow(const MainWindow&) = delete;
  MainWindow& operator=(const MainWindow&) = delete;

  // Loads the library, creates and shows the window; throws AppError.
  void Create();
  HWND Handle() const { return hwnd; }

  // Keyboard routing for the message loop: KeyFor decides without side
  // effects, ObserveKey keeps the Alt-alone state, Run performs.
  std::optional<KeyCommand> KeyFor(const MSG& message) const;
  void ObserveKey(const MSG& message);
  void Run(const KeyCommand& key);

  // A second instance asked this one to come forward.
  void Activate();

private:
  static LRESULT CALLBACK Procedure(HWND window, UINT message, WPARAM wParam, LPARAM lParam);
  LRESULT Dispatch(UINT message, WPARAM wParam, LPARAM lParam);
  void Wire();
  void LoadLibraryData();
  void ShowStartupNotes();

  // ===== Layout =====
  float Scale() const;
  int Px(float dip) const;
  void Layout();
  float PlaylistWidth(float panelsWidth) const;
  float InfoMinimum(bool beside) const;
  bool LyricsBeside() const;
  SIZE MinimumTrackSize() const;
  void PaintBackground(HDC dc, const RECT& area);
  HRESULT CaptureClient();
  void UpdatePanelLayout();
  void DragColumn(int x);
  void DragRow(int y);
  double CurrentFileFraction() const;

  // ===== Operations =====
  void StartOperation(Task task);
  Task Guard(Task inner);
  void ShowError(const std::wstring& message);
  void FinishCloseIfReady();
  // Status bar: a notice shows for a few seconds, progress until replaced,
  // then the bar returns to the playback state.
  void SetStatus(const std::wstring& text);
  void SetProgress(const std::wstring& text);
  void SetMediaWarning(const std::wstring& text);
  void ShowRestingStatus();
  std::wstring RestingStatus() const;
  void SaveSoon();
  void SaveSettingsNow();
  void ResolveFormats();
  void DetectFormats();

  // ===== Selection and memory =====
  void SelectPlaylist(const PlaylistPtr& playlist);
  void SetSelectedTrack(const TrackPtr& track);
  TrackPtr RememberedTrack() const;
  PlaylistMemory* MemoryFor(const GUID& playlist);
  void RememberSelection(const TrackPtr& track);
  void RememberPlayingPosition();
  void ShowPlaylist();
  void RefreshInfo();
  void RefreshFileCommands();
  void RefreshLibrarySummary();

  // ===== Playback =====
  Task Play(TrackPtr track, PlaylistPtr playlist, bool recordSelection = true, bool resume = true);
  Task PlayPause();
  Task Advance(bool previous = false, bool ended = false);
  void UpdatePlayback();
  void UpdatePosition();
  void UpdateLyrics();
  void FinishSeek();
  void SetVolume(double volume);
  void ToggleMute();
  void ShowModeMenu();
  void ShowPlayingTrack();

  // ===== Artwork and lyrics =====
  Task LoadArtwork(TrackPtr track);
  Task LoadLyrics(TrackPtr track);
  void ReloadTrackMedia();

  // ===== Playlists and files =====
  void NewPlaylist();
  void ShowPlaylistOptions(const PlaylistPtr& playlist, POINT screen);
  void RenamePlaylist(const PlaylistPtr& playlist);
  void DeletePlaylist(const PlaylistPtr& playlist);
  void EnsureUniqueName(const std::wstring& name, const PlaylistPtr& except) const;
  void ReorderPlaylists(const std::vector<PlaylistPtr>& moving, int insertion);
  void AddFiles();
  Task AddPaths(std::vector<std::wstring> paths);
  void RemoveTracks(const std::vector<TrackPtr>& tracks);
  void MoveTrack(int offset);
  void ReorderTracks(const std::vector<TrackPtr>& moving, int insertion);
  void ShowFileMenu(POINT screen, const TrackPtr& row);
  void RefreshRaw(Track& track);
  Task EditSettings();
  void OpenWinsap();
  void ShowInExplorer();
  void OpenLibraryFolder();

  // ===== Editing (mainediting.cpp) =====
  void EditSelectedFiles();
  void FetchProperty();
  void FetchPlaylist();
  Task EditFiles(std::vector<TrackPtr> tracks, MetadataEdit edit, CancelToken token);
  Task CommitEdit(std::vector<std::wstring> paths, MetadataEdit edit, CancelToken token);
  void SaveReferences(const std::vector<EditedFile>& files, const std::vector<std::wstring>& paths, const MetadataEdit& edit);

  // ===== Window =====
  HMENU BuildMenu(int index);
  void Command(UINT id);
  void ToggleInfo();
  void ToggleLyrics();
  void RestoreWindowLayout();
  void CaptureWindowLayout();
  void Close();
  void ApplyTheme();

  LibraryStore& store;
  PlayerSettings settings;
  std::vector<PlaylistPtr> playlists;
  PlaylistPtr selectedPlaylist;
  PlaylistPtr playingPlaylist;
  TrackPtr selectedTrack;
  TrackPtr propertyFetchTrack;
  std::unique_ptr<PlaybackService> playback;
  PlaybackOrder order;
  OnlineSongLookup lookup;

  HWND hwnd = nullptr;
  MenuBar menu;
  PlaylistPanel playlistPanel;
  FileHeader fileHeader;
  FileTable table;
  DetailsPanel details;
  ControlsPanel controls;
  StatusBar status;

  bool ready = false;
  bool resuming = false;
  bool seeking = false;
  bool closing = false;
  bool editingFiles = false;
  bool advanceAfterEdit = false;
  bool altAlone = false;
  bool statusNotice = false;
  // The notice is about the selected track's artwork or lyrics, so it is
  // stale as soon as another track is selected.
  bool mediaNotice = false;
  HWND lastFocus = nullptr;
  std::wstring capturePath;
  UINT captureMessage = 0;
  int liveOperations = 0;
  int pendingMediaLoads = 0;
  CancelToken lifetime = NewCancelToken();
  CancelToken artworkToken = NewCancelToken();
  CancelToken lyricsToken = NewCancelToken();
  LyricsDocument currentLyrics;
  int currentLyric = -1;
  double unmutedVolume = 0.75;

  // Layout: DIPs, as stored in settings.json.
  double playlistWidth = 235;
  double fileFraction = 0.6;
  bool startMaximized = false;
  RECT playlistBorder{};
  RECT fileBorder{};
  RECT infoBorder{};
  RECT columnDivider{};
  RECT rowDivider{};
  int borderPixels = 1;
  enum class Drag { None, Column, Row } dragging = Drag::None;
  float dragGrab = 0;
};

} // namespace wplayer
