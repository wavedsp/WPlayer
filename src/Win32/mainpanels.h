/************************************************************************
 *
 *  WPlayer - Main window panels
 *
 *  FILE:      mainpanels.h
 *
 *  PURPOSE:   The painted parts of MainWindow.xaml: the status bar, the
 *             playlist panel with its reorderable list, the file-panel
 *             header, the playback controls, the information details and
 *             the lyrics list. They only display state and report clicks;
 *             MainWindow owns the behaviour.
 *
 *  Update:    2026.11 Native Win32 port (2.0.0)
 *
 ************************************************************************/

#pragma once

#include "graphics.h"
#include "lyrics.h"
#include "models.h"
#include "panel.h"

#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace wplayer {

// ===================== Status bar =======================

class StatusBar : public Panel {
public:
  static constexpr float Height = 32;
  HWND Create(HWND parent);
  void SetText(const std::wstring& value);
  void SetSummary(const std::wstring& value);
  void SetRaw(const std::wstring& value);
  Widget* raw = nullptr;

protected:
  void OnLayout() override;
  void OnPaint(Canvas& canvas) override;

private:
  std::wstring text = L"Ready";
  std::wstring summary;
  RectF summaryRect;
  float separator = 0;
  Widget* region = nullptr;
};

// ===================== Playlists =======================

class PlaylistList : public Panel {
public:
  HWND Create(HWND parent);
  void SetPlaylists(const std::vector<PlaylistPtr>& items);
  void SetSelected(const PlaylistPtr& playlist);
  const PlaylistPtr& Selected() const { return selected; }
  void ScrollIntoView(const PlaylistPtr& playlist);
  void ThemeChanged() override;

  std::function<void(const PlaylistPtr&)> onSelect;
  // screen is the options button's bottom-left corner (WPF PlacementMode.Bottom).
  std::function<void(const PlaylistPtr&, POINT screen)> onOptions;
  std::function<void(const std::vector<PlaylistPtr>& moving, int insertion)> onReorder;

protected:
  void OnPaint(Canvas& canvas) override;
  void OnLayout() override;
  bool OnMessage(UINT message, WPARAM wParam, LPARAM lParam, LRESULT& result) override;
  void OnFinger(float distance, bool) override { ScrollTo(offset - distance); }

private:
  int RowAt(float y) const;
  RectF RowRect(int row) const;
  RectF OptionsRect(int row) const;
  void UpdateScroll();
  void ScrollTo(float value);
  void Choose(int row);
  std::optional<int> InsertionAt(float y, float& lineY) const;
  void EndDrag(bool drop);
  void UpdateTip(int row, float x);

  std::vector<PlaylistPtr> playlists;
  PlaylistPtr selected;
  float offset = 0;
  int hotRow = -1;
  int hotOptions = -1;
  int pressedOptions = -1;
  Widget* tip = nullptr;
  PlaylistPtr dragCandidate;
  POINT dragStart{};
  bool dragging = false;
  std::optional<float> insertionLine;
  float lastDragY = 0;
};

class PlaylistPanel : public Panel {
public:
  static constexpr float HeaderHeight = 47;
  HWND Create(HWND parent);
  PlaylistList list;
  Widget* add = nullptr;

protected:
  void OnLayout() override;
  void OnPaint(Canvas& canvas) override;

private:
  float NoteHeight() const;
};

// ===================== File panel header =======================

class FileHeader : public Panel {
public:
  static constexpr float Height = 47;
  HWND Create(HWND parent);
  void SetHeading(const std::wstring& heading, const std::wstring& summary);
  Widget* add = nullptr;
  Widget* edit = nullptr;
  Widget* fetch = nullptr;

protected:
  void OnLayout() override;
  void OnPaint(Canvas& canvas) override;

private:
  std::wstring heading = L"Select or create a playlist";
  std::wstring summary;
  Widget* headingTip = nullptr;
};

// ===================== Playback controls =======================

class ControlsPanel : public Panel {
public:
  static constexpr float Height = 103;
  HWND Create(HWND parent);
  // For the Lister plugin: no playlist, so no Previous, Next, play order or
  // information toggle, and a layout that also fits a narrow panel.
  void UseSingleFile();
  void SetNowPlaying(const std::wstring& text, bool enabled);
  void SetState(const std::wstring& text);
  void SetTime(const std::wstring& text);
  void SetVolumeText(const std::wstring& text);

  Widget* info = nullptr;
  Widget* position = nullptr;
  Widget* previous = nullptr;
  Widget* back = nullptr;
  Widget* stop = nullptr;
  Widget* play = nullptr;
  Widget* forward = nullptr;
  Widget* next = nullptr;
  Widget* mute = nullptr;
  Widget* volume = nullptr;
  Widget* mode = nullptr;
  std::function<void()> onNowPlaying;

protected:
  void OnLayout() override;
  void OnPaint(Canvas& canvas) override;
  bool OnMessage(UINT message, WPARAM wParam, LPARAM lParam, LRESULT& result) override;

private:
  std::wstring state;
  std::wstring time = L"0:00 / 0:00";
  std::wstring volumeText = L"75%";
  RectF stateRect, timeRect, volumeTextRect;
  Widget* nowPlaying = nullptr;
  bool nowPlayingPressed = false;
  bool singleFile = false;
  bool timeShown = true, volumeTextShown = true;
};

// ===================== Lyrics =======================

class LyricsList : public Panel {
public:
  HWND Create(HWND parent);
  void SetDocument(const LyricsDocument* document);
  void SetCurrent(int index);
  void CenterCurrent();
  void ThemeChanged() override;

protected:
  void OnPaint(Canvas& canvas) override;
  void OnLayout() override;
  bool OnMessage(UINT message, WPARAM wParam, LPARAM lParam, LRESULT& result) override;
  void OnFinger(float distance, bool end) override;

private:
  void Measure();
  void UpdateScroll();
  void ScrollTo(float value);
  float ViewWidth() const;

  const LyricsDocument* document = nullptr;
  std::vector<float> tops;   // row tops; one extra entry for the content height
  float measuredWidth = -1;
  int current = -1;
  float offset = 0;
  ULONGLONG heldUntil = 0;   // tick count; scrolled by finger, not following the song
  Widget* tip = nullptr;
};

// ===================== Information details =======================

struct TrackInfo {
  std::wstring title;
  std::wstring artistAlbum;
  std::wstring format;
  std::wstring path;
  std::wstring issue;
};

// The information lines of a track.
TrackInfo Describe(const Track& track);

class DetailsPanel : public Panel {
public:
  // Lyrics go beside the information lines once both fit: the lines keep
  // room for the cover and a typical format line, the lyrics a readable
  // column. Wider panels split the content evenly.
  static constexpr float Padding = 14;
  static constexpr float ColumnGap = 16;
  static constexpr float MetadataPreferred = 560;
  static constexpr float LyricsMinimum = 320;
  static constexpr float BesideMinimumWidth = 2 * Padding + MetadataPreferred + ColumnGap + LyricsMinimum;

  HWND Create(HWND parent);
  void SetInfo(TrackInfo value);
  void SetCover(std::shared_ptr<const ImageFrame> image);
  // beside: lyrics in the right column; lyricsVisible: AreLyricsVisible.
  void SetArrangement(bool beside, bool lyricsVisible);
  // The metadata block's height for a given panel width, in DIPs.
  float MetadataHeight(float panelWidth) const;
  LyricsList lyrics;

protected:
  void OnLayout() override;
  void OnPaint(Canvas& canvas) override;

private:
  float MetadataWidth(float panelWidth) const;
  TrackInfo info;
  std::shared_ptr<const ImageFrame> cover;
  std::shared_ptr<DeviceImage> coverImage;
  bool beside = false;
  bool lyricsVisible = false;
  Widget* titleTip = nullptr;
  Widget* artistTip = nullptr;
  Widget* formatTip = nullptr;
  Widget* pathTip = nullptr;
};

} // namespace wplayer
