/************************************************************************
 *
 *  WPlayer - About dialog
 *
 *  FILE:      about.cpp
 *
 *  PURPOSE:   A painted, theme-following equivalent of 1.x AboutDialog:
 *             570 DIPs wide, the 64 px application icon on the left, the
 *             version from version.h, the keys and playback modes and the
 *             library folder, closed by OK, Enter or Escape. It runs its
 *             own modal loop with the owner disabled, like ShowDialog.
 *
 *  Update:    2026.11 Native Win32 port (2.0.0)
 *
 ************************************************************************/

#include "about.h"

#include "panel.h"
#include "resource.h"
#include "version.h"

#include <algorithm>
#include <cmath>

namespace wplayer {

namespace {

constexpr float OuterWidth = 570;
constexpr float Margin = 20;
constexpr float IconSize = 64;
constexpr float IconGap = 18;

const wchar_t* const Title = L"WPlayer " WPLAYER_VERSION_WSTRING;
const wchar_t* const Subtitle = L"Playlist-focused audio listening";
const wchar_t* const Body =
  L"Double-click a file to play. Space: play/pause.\nCtrl+N: new playlist. Ctrl+O: add files.\n"
  L"Ctrl+Left/Right: previous/next track. Delete: remove selected files.\n\n"
  L"One file only plays once and stops. In order stops after the last file.\n"
  L"Shuffle visits each file once per cycle; Random can repeat before every file has played.\n"
  L"List loop repeats the list; One file loop repeats the current track.";

class AboutWindow : public Panel {
public:
  explicit AboutWindow(std::wstring library) : libraryLine(L"Library: " + std::move(library)) {}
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
    float title, subtitle, body, licenses;
  };
  Blocks Measure(float textWidth) const;
  Widget* ok = nullptr;
  HWND icon = nullptr;
  HICON iconImage = nullptr;
  HBRUSH background = nullptr;
  float clientWidth = OuterWidth;
  std::wstring libraryLine;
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
    Gfx::Measure(Body, Wrapped(), textWidth).height, Gfx::Measure(libraryLine, Wrapped(), textWidth).height };
}

float AboutWindow::ContentHeight(float w) const
{
  const Blocks blocks = Measure(w - 2 * Margin - IconSize - IconGap);
  const float text = blocks.title + 3 + blocks.subtitle + 16 + blocks.body + 16 + blocks.licenses;
  return Margin + std::max(IconSize, text) + 18 + Metrics::ButtonHeight + Margin;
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

  // WPF's Width includes the frame; size the client so the outer width is 570 DIPs.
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
  ok->rect = { width - Margin - buttonWidth, bottom - Metrics::ButtonHeight, width - Margin, bottom };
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
  c.Text(Title, { left, y, right, y + blocks.title }, Wrapped(22, true), p.text);
  y += blocks.title + 3;
  c.Text(Subtitle, { left, y, right, y + blocks.subtitle }, Wrapped(), p.text);
  y += blocks.subtitle + 16;
  c.Text(Body, { left, y, right, y + blocks.body }, Wrapped(), p.text);
  y += blocks.body + 16;
  c.Text(libraryLine, { left, y, right, y + blocks.licenses }, Wrapped(), p.text);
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
void ShowAbout(HWND owner, const std::wstring& library)
{
  AboutWindow about(library);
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

} // namespace wplayer
