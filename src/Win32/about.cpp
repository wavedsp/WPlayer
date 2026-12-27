/************************************************************************
 *
 *  WPlayer - About dialog
 *
 *  FILE:      about.cpp
 *
 *  PURPOSE:   A painted, theme-following About box laid out like WinSap's:
 *             the 64 px application icon on the left, then the name in the
 *             accent colour, what the program is, the version from
 *             version.h, the copyright and the author, with OK centred
 *             below. Enter or Escape closes it. It runs its own modal loop
 *             with the owner disabled, like ShowDialog. The keys and
 *             playback modes are in Help Topics.
 *
 *  Update:    2026.11 Native Win32 port (2.0.0)
 *             2026.11 WinSap layout; the keys moved to Help Topics
 *
 ************************************************************************/

#include "about.h"

#include "helpwindow.h"
#include "panel.h"
#include "resource.h"
#include "version.h"

#include <algorithm>
#include <cmath>

namespace wplayer {

namespace {

constexpr float OuterWidth = 440;
constexpr float Margin = 24;
constexpr float IconSize = 64;
constexpr float IconGap = 22;

const wchar_t* const Title = L"WPlayer";
const wchar_t* const Subtitle = L"Playlist-focused audio player";
const wchar_t* const Body =
  L"Version " WPLAYER_VERSION_WSTRING L"\nCopyright 2026 Tian Wang\n\nTian Wang @ Bellevue WA, USA";

class AboutWindow : public Panel {
public:
  AboutWindow() = default;
  HWND Open(HWND owner);
  float ClientWidth() const { return clientWidth; }
  float ContentHeight(float width) const;
  bool done = false;

protected:
  void OnPaint(Canvas& canvas) override;
  void OnLayout() override;
  bool OnMessage(UINT message, WPARAM wParam, LPARAM lParam, LRESULT& result) override;

private:
  struct Blocks {
    float title, subtitle, body;
  };
  Blocks Measure(float textWidth) const;
  Widget* ok = nullptr;
  HWND icon = nullptr;
  HICON iconImage = nullptr;
  HBRUSH background = nullptr;
  float clientWidth = OuterWidth;
};

TextStyle Wrapped(float size = 13, bool semibold = false)
{
  TextStyle style;
  style.size = size;
  style.semibold = semibold;
  style.wrap = true;
  style.ellipsis = false;
  style.centerVertically = false;
  return style;
}

AboutWindow::Blocks AboutWindow::Measure(float textWidth) const
{
  return { Gfx::Measure(Title, Wrapped(22, true), textWidth).height, Gfx::Measure(Subtitle, Wrapped(), textWidth).height,
    Gfx::Measure(Body, Wrapped(), textWidth).height };
}

float AboutWindow::ContentHeight(float w) const
{
  const Blocks blocks = Measure(w - 2 * Margin - IconSize - IconGap);
  const float text = blocks.title + 4 + blocks.subtitle + 14 + blocks.body;
  return Margin + std::max(IconSize, text) + 24 + Metrics::ButtonHeight + Margin;
}

HWND AboutWindow::Open(HWND owner)
{
  Create(owner, WS_POPUP | WS_CAPTION | WS_SYSMENU | WS_CLIPCHILDREN, WS_EX_DLGMODALFRAME);
  SetWindowTextW(hwnd, L"About WPlayer");
  Theme::StyleWindow(hwnd);
  ok = &Add(WidgetType::Button);
  ok->text = L"OK";
  ok->onClick = [this] { done = true; };
  background = CreateSolidBrush(Theme::Current().windowBackground.ToColorRef());
  icon = CreateWindowExW(0, L"STATIC", nullptr, WS_CHILD | WS_VISIBLE | SS_ICON | SS_REALSIZECONTROL, 0, 0, 0, 0, hwnd, nullptr,
    GetModuleHandleW(nullptr), nullptr);

  // WPF's Width includes the frame; size the client so the outer width is 440 DIPs.
  const UINT dpi = GetDpiForWindow(owner);
  const float scale = dpi / 96.0f;
  RECT frame{ 0, 0, 100, 100 };
  AdjustWindowRectExForDpi(&frame, WS_POPUP | WS_CAPTION | WS_SYSMENU, FALSE, WS_EX_DLGMODALFRAME, dpi);
  const int frameWidth = (frame.right - frame.left) - 100;
  const int frameHeight = (frame.bottom - frame.top) - 100;
  const int outerWidth = static_cast<int>(std::lround(OuterWidth * scale));
  clientWidth = (outerWidth - frameWidth) / scale;
  const int outerHeight = static_cast<int>(std::lround(ContentHeight(clientWidth) * scale)) + frameHeight;
  RECT ownerRect{};
  GetWindowRect(owner, &ownerRect);
  const int x = (ownerRect.left + ownerRect.right - outerWidth) / 2;
  const int y = (ownerRect.top + ownerRect.bottom - outerHeight) / 2;
  SetWindowPos(hwnd, nullptr, x, y, outerWidth, outerHeight, SWP_NOZORDER | SWP_NOACTIVATE);

  const int iconPixels = static_cast<int>(std::lround(IconSize * scale));
  iconImage = static_cast<HICON>(LoadImageW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(IDI_WPLAYER), IMAGE_ICON, iconPixels, iconPixels,
    LR_DEFAULTCOLOR));
  SendMessageW(icon, STM_SETICON, reinterpret_cast<WPARAM>(iconImage), 0);
  OnLayout();
  ShowWindow(hwnd, SW_SHOW);
  return hwnd;
}

void AboutWindow::OnLayout()
{
  if (!ok) return;
  const float buttonWidth = std::max(85.0f, Gfx::Measure(ok->text, TextStyle{}).width + 26);
  const float bottom = height - Margin;
  const float left = (width - buttonWidth) / 2;
  ok->rect = { left, bottom - Metrics::ButtonHeight, left + buttonWidth, bottom };
  const float s = Scale();
  const int size = static_cast<int>(std::lround(IconSize * s));
  SetWindowPos(icon, nullptr, static_cast<int>(std::lround(Margin * s)), static_cast<int>(std::lround(Margin * s)), size, size,
    SWP_NOZORDER | SWP_NOACTIVATE);
}

void AboutWindow::OnPaint(Canvas& c)
{
  const Palette& p = Theme::Current();
  c.Clear(p.windowBackground);
  const float left = Margin + IconSize + IconGap;
  const float right = width - Margin;
  const Blocks blocks = Measure(right - left);
  float y = Margin;
  c.Text(Title, { left, y, right, y + blocks.title }, Wrapped(22, true), p.accentText);
  y += blocks.title + 4;
  c.Text(Subtitle, { left, y, right, y + blocks.subtitle }, Wrapped(), p.text);
  y += blocks.subtitle + 14;
  c.Text(Body, { left, y, right, y + blocks.body }, Wrapped(), p.text);
  DrawWidgets(c);
}

bool AboutWindow::OnMessage(UINT message, WPARAM wParam, LPARAM, LRESULT& result)
{
  switch (message) {
  case WM_CTLCOLORSTATIC:
    result = reinterpret_cast<LRESULT>(background);
    return true;
  case WM_GETDLGCODE:
    result = DLGC_WANTALLKEYS;
    return true;
  case WM_KEYDOWN:
    if (wParam == VK_RETURN || wParam == VK_ESCAPE) {
      done = true;
      result = 0;
      return true;
    }
    return false;
  case WM_CLOSE:
    done = true;
    result = 0;
    return true;
  case WM_DESTROY:
    if (iconImage) DestroyIcon(iconImage);
    iconImage = nullptr;
    if (background) DeleteObject(background);
    background = nullptr;
    return false;
  }
  return false;
}

} // namespace

/*****************************************************************************
 * ShowAbout
 *
 * Modal like ShowDialog: the owner is disabled while the nested loop runs,
 * and re-enabled before the dialog is destroyed so activation returns to it.
 *
 *****************************************************************************/
void ShowAbout(HWND owner)
{
  AboutWindow about;
  const HWND window = about.Open(owner);
  if (!window) return;
  EnableWindow(owner, FALSE);
  SetForegroundWindow(window);
  SetFocus(window);
  MSG message{};
  bool quit = false;
  while (!about.done) {
    const BOOL got = GetMessageW(&message, nullptr, 0, 0);
    if (got <= 0) {
      quit = true;
      break;
    }
    TranslateMessage(&message);
    DispatchMessageW(&message);
  }
  EnableWindow(owner, TRUE);
  SetActiveWindow(owner);
  DestroyWindow(window);
  if (quit) PostQuitMessage(static_cast<int>(message.wParam));
}

/*****************************************************************************
 * ShowHelpTopics
 *
 * The page follows the current light or dark palette and accent.
 *
 *****************************************************************************/
void ShowHelpTopics(HWND owner, const std::wstring& library)
{
  std::wstring text =
    L"# WPlayer Help\n"
    L"WPlayer plays your audio files from playlists. Playlists, settings and remembered positions are kept "
    L"in the library folder, " + library + L", and saved as you go.\n"

    L"## The window\n"
    L"- **Playlists** (left): **+** creates a playlist. Each playlist's **...** menu renames or deletes it. "
    L"Drag a playlist name to reorder the list.\n"
    L"- **Files** (upper right): **+** or drag-and-drop adds files; the pencil edits file properties and "
    L"the refresh icon fetches properties online. Click a column heading to sort the view; the number "
    L"column is the playing order. Drag rows to reorder them.\n"
    L"- **Information** (lower right): title, artist and album, format, path, cover art and lyrics. The "
    L"chevron beside the playing file name folds it away; click that name to jump to the playing file.\n"
    L"- **Toolbar** (bottom): previous and next track, five seconds back or forward, stop, play and pause, "
    L"volume and mute, and the position bar for seeking.\n"
    L"On a touch screen, move a long list or the lyrics with one finger. Timed lyrics follow the song again "
    L"about four seconds later. To reorder a long list by finger, start the drag sideways.\n"
    L"Both dividers can be dragged. Each playlist remembers its own selected file and position, so "
    L"switching away and back returns to where you were.\n"

    L"## Playing\n"
    L"Double-click a file to play it. The playback mode decides what happens at the end of a track:\n"
    L"One file only\tPlay the current file once, then stop\n"
    L"In order\tNext file; stop at the end of the list\n"
    L"List loop\tNext file; start again at the end of the list\n"
    L"Shuffle\tEvery file once per cycle, then reshuffle\n"
    L"Random\tA fresh random choice each time; files can repeat\n"
    L"One file loop\tRepeat the current file\n"
    L"Browsing another playlist does not change what is playing.\n"
    L"WAV, MP3, WMA and headerless RAW/PCM always play; AAC, AIFF, FLAC, M4A, MKA, Ogg and Opus play when "
    L"Windows has their codecs (**Options > Detect Supported Formats**). The RAW sample rate, channels and "
    L"bits are set in **Options > Settings**, or by clicking the RAW readout.\n"

    L"## Files and properties\n"
    L"Right-click a file for **Play**, **Open in WinSap**, **Show in Explorer**, **Edit file properties**, "
    L"**Fetch property**, **Move up**, **Move down** and **Remove**. Removing takes the entry off the "
    L"playlist; the audio file is not deleted.\n"
    L"**Edit file properties** changes the file name, title, artist and album of one file, or the artist "
    L"and album of several. Only checked fields are written, without re-encoding the audio.\n"

    L"## Lyrics and online lookup\n"
    L"Lyrics come from a .lrc file with the same name as the audio file, or from lyrics embedded in MP3 "
    L"and WMA files. Timed lyrics follow the music with the current line in bold. **Options > Show "
    L"lyrics** hides them.\n"
    L"- **Fetch property** looks up one file: pick a match, choose the fields to write, and preview and "
    L"save a lyrics version.\n"
    L"- The **refresh icon** fetches confident matches for the whole playlist, without renaming files or "
    L"replacing existing lyrics and pictures.\n"
    L"Lookups use LRCLIB for properties and lyrics, and MusicBrainz with the Cover Art Archive for "
    L"pictures. NetEase Cloud Music lyrics can be added in **Options > Settings**. Only "
    L"titles, artists and albums are sent; nothing is fetched unless you ask.\n"

    L"## Appearance and WinSap\n"
    L"**Options > Settings** chooses Light, Dark or Follow system, and a Blue, Green, Red, Purple or "
    L"Grey accent. **Open in WinSap** opens the original file in WinSap, found beside WPlayer or set in "
    L"Options.\n"

    L"## Shortcut keys\n"
    L"### Playing\n"
    L"Space\tPlay or pause\n"
    L"Ctrl+Left\tPrevious track\n"
    L"Ctrl+Right\tNext track\n"
    L"Double-click a file\tPlay that file\n"
    L"### Playlists and files\n"
    L"Ctrl+N\tNew playlist\n"
    L"Ctrl+O\tAdd files\n"
    L"Delete\tRemove the selected files from the playlist\n"
    L"Ctrl+A\tSelect all files\n"
    L"Up, Down, Page Up, Page Down, Home, End\tMove in the playlist or file list; Shift extends the selection\n"
    L"Shift+F10 or Menu key\tFile context menu\n"
    L"### Window\n"
    L"Alt or F10\tMenu bar\n"
    L"F1\tHelp Topics\n";
  const Palette& p = Theme::Current();
  const wavedsp::HelpTheme theme{ p.surface.ToColorRef(), p.text.ToColorRef(), p.accentText.ToColorRef(), p.accentText.ToColorRef(),
    p.muted.ToColorRef(), p.gridLine.ToColorRef(), p.dark };
  wavedsp::ShowHelp(owner, L"WPlayer Help Topics", text, theme, MAKEINTRESOURCEW(IDI_WPLAYER));
}

} // namespace wplayer
