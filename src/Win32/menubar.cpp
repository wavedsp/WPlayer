/************************************************************************
 *
 *  WPlayer - Menu bar
 *
 *  FILE:      menubar.cpp
 *
 *  PURPOSE:   Painting and the popup tracking loop. A WH_MSGFILTER hook
 *             watches the menu's modal loop so Left/Right and mouse moves
 *             over another title close the popup and open the neighbour,
 *             which a TrackPopupMenu-based bar otherwise cannot do.
 *
 *  Update:    2026.11 Native Win32 port (2.0.0)
 *
 ************************************************************************/

#include "menubar.h"

#include <windowsx.h>

#include <algorithm>

namespace wplayer {

namespace {
constexpr float StartX = 4;
constexpr float ItemPadding = 7;
constexpr float ItemGap = 0;
// WPF menus use SystemFonts.MenuFontSize (9 pt), not the window's 13 DIPs.
TextStyle MenuText()
{
  TextStyle style;
  style.size = 12;
  return style;
}
constexpr float HoverHeight = 20;
}

MenuBar* MenuBar::tracking = nullptr;

HWND MenuBar::Create(HWND parent, std::vector<std::wstring> texts)
{
  Panel::Create(parent);
  for (const std::wstring& text : texts) {
    Title title;
    for (size_t i = 0; i < text.size(); i++) {
      if (text[i] == L'&' && i + 1 < text.size()) {
        title.mnemonic = title.text.size();
        continue;
      }
      title.text += text[i];
    }
    titles.push_back(std::move(title));
  }
  return hwnd;
}

void MenuBar::OnLayout()
{
  const TextStyle ui = MenuText();
  float x = StartX;
  for (Title& title : titles) {
    const float w = Gfx::Measure(title.text, ui).width + 2 * ItemPadding;
    const float top = (height - HoverHeight) / 2;
    title.rect = { x, top, x + w, top + HoverHeight };
    x += w + ItemGap;
  }
}

int MenuBar::TitleAt(float x, float y) const
{
  for (size_t i = 0; i < titles.size(); i++) {
    const RectF& r = titles[i].rect;
    if (x >= r.left && x < r.right && y >= 0 && y < height) return static_cast<int>(i);
  }
  return -1;
}

void MenuBar::OnPaint(Canvas& c)
{
  const Palette& p = Theme::Current();
  c.Clear(p.headerBackground);
  TextStyle ui = MenuText();
  ui.align = DWRITE_TEXT_ALIGNMENT_CENTER;
  ui.ellipsis = false;
  for (size_t i = 0; i < titles.size(); i++) {
    const Title& title = titles[i];
    const int index = static_cast<int>(i);
    const bool highlighted = index == openIndex || index == hotIndex;
    if (highlighted) c.FillRound(c.Snap(title.rect), 2, p.controlHover);
    c.Text(title.text, title.rect, ui, p.text);
    if (keyboard && title.mnemonic < title.text.size()) {
      // Access keys are underlined only while the keyboard drives the menu, as in Windows.
      const TextStyle measure = MenuText();
      const float textWidth = Gfx::Measure(title.text, measure).width;
      const float start = (title.rect.left + title.rect.right - textWidth) / 2;
      const float before = Gfx::Measure(std::wstring_view(title.text).substr(0, title.mnemonic), measure).width;
      const float after = Gfx::Measure(std::wstring_view(title.text).substr(0, title.mnemonic + 1), measure).width;
      const float baseline = (title.rect.top + title.rect.bottom) / 2 + Gfx::LineHeight(measure) / 2 - 2;
      c.Fill(c.Snap(RectF{ start + before, baseline, start + after, baseline + 1 }), p.text);
    }
  }
}

void MenuBar::EnterKeyboardMode()
{
  if (titles.empty()) return;
  keyboard = true;
  hotIndex = 0;
  previousFocus = GetFocus();
  SetFocus(hwnd);
  Invalidate();
}

void MenuBar::ExitKeyboardMode()
{
  if (!keyboard) return;
  keyboard = false;
  hotIndex = -1;
  Invalidate();
  const HWND restore = previousFocus;
  previousFocus = nullptr;
  if (GetFocus() == hwnd) SetFocus(restore && IsWindow(restore) ? restore : GetParent(hwnd));
}

int MenuBar::MnemonicIndex(wchar_t key) const
{
  const wchar_t upper = static_cast<wchar_t>(towupper(key));
  for (size_t i = 0; i < titles.size(); i++) {
    const Title& title = titles[i];
    const bool match = title.mnemonic < title.text.size() && towupper(title.text[title.mnemonic]) == upper;
    if (match) return static_cast<int>(i);
  }
  return -1;
}

void MenuBar::OpenByIndex(int index)
{
  if (index < 0 || index >= static_cast<int>(titles.size())) return;
  if (!keyboard) previousFocus = GetFocus();
  keyboard = true;
  Track(index, true);
}

/*****************************************************************************
 * MenuBar::Track
 *
 * Opens titles one after another while the hook asks to switch; a chosen
 * command ends the loop and runs after the popup is gone.
 *
 *****************************************************************************/
void MenuBar::Track(int index, bool selectFirst)
{
  int current = index;
  bool first = selectFirst;
  UINT command = 0;
  while (current >= 0 && onBuild) {
    openIndex = current;
    hotIndex = current;
    switchTo = -1;
    Invalidate();
    UpdateWindow(hwnd);
    topMenu = onBuild(current);
    selectedMenu = topMenu;
    selectedIsPopup = false;
    const float s = Scale();
    const RectF& r = titles[static_cast<size_t>(current)].rect;
    POINT origin{ static_cast<LONG>(r.left * s), static_cast<LONG>(r.bottom * s) };
    ClientToScreen(hwnd, &origin);
    TPMPARAMS exclude{ sizeof(exclude) };
    POINT topLeft{ static_cast<LONG>(r.left * s), static_cast<LONG>(r.top * s) };
    ClientToScreen(hwnd, &topLeft);
    exclude.rcExclude = { topLeft.x, topLeft.y, topLeft.x + static_cast<LONG>(r.Width() * s), origin.y };
    // A queued Down arrow makes the menu loop highlight its first item, as keyboard-opened menus do.
    if (first) PostMessageW(hwnd, WM_KEYDOWN, VK_DOWN, 0);
    tracking = this;
    hook = SetWindowsHookExW(WH_MSGFILTER, &Filter, nullptr, GetCurrentThreadId());
    command = Theme::TrackMenu(topMenu, TPM_RETURNCMD | TPM_LEFTALIGN | TPM_TOPALIGN | TPM_VERTICAL | TPM_LEFTBUTTON,
      origin.x, origin.y, hwnd, &exclude);
    if (hook) UnhookWindowsHookEx(hook);
    hook = nullptr;
    tracking = nullptr;
    DestroyMenu(topMenu);
    topMenu = nullptr;
    if (command != 0) break;
    current = switchTo;
    first = switchByKeyboard;
  }
  openIndex = -1;
  hotIndex = -1;
  const bool wasKeyboard = keyboard;
  keyboard = false;
  Invalidate();
  if (wasKeyboard) {
    const HWND restore = previousFocus;
    previousFocus = nullptr;
    if (GetFocus() == hwnd) SetFocus(restore && IsWindow(restore) ? restore : GetParent(hwnd));
  }
  if (command != 0 && onCommand) onCommand(command);
}

LRESULT CALLBACK MenuBar::Filter(int code, WPARAM wParam, LPARAM lParam)
{
  MenuBar* bar = tracking;
  if (code == MSGF_MENU && bar) {
    const MSG* msg = reinterpret_cast<const MSG*>(lParam);
    const int count = static_cast<int>(bar->titles.size());
    if (msg->message == WM_KEYDOWN && (msg->wParam == VK_LEFT || msg->wParam == VK_RIGHT)) {
      const bool left = msg->wParam == VK_LEFT;
      // Left closes an open submenu and Right opens one; otherwise both move to the neighbouring title.
      const bool inTop = bar->selectedMenu == bar->topMenu;
      const bool move = left ? inTop : !bar->selectedIsPopup;
      if (move) {
        bar->switchTo = (bar->openIndex + (left ? count - 1 : 1)) % count;
        bar->switchByKeyboard = true;
        EndMenu();
        return TRUE;
      }
    }
    else if (msg->message == WM_MOUSEMOVE || msg->message == WM_LBUTTONDOWN) {
      POINT point = msg->pt;
      ScreenToClient(bar->hwnd, &point);
      const int index = bar->TitleAt(bar->ToDip(point.x), bar->ToDip(point.y));
      const bool overOther = index >= 0 && index != bar->openIndex;
      const bool clickOpen = msg->message == WM_LBUTTONDOWN && index >= 0 && index == bar->openIndex;
      if (overOther) {
        bar->switchTo = index;
        bar->switchByKeyboard = false;
        EndMenu();
        return TRUE;
      }
      if (clickOpen) {
        bar->switchTo = -1;
        EndMenu();
        return TRUE;
      }
    }
  }
  return CallNextHookEx(nullptr, code, wParam, lParam);
}

bool MenuBar::OnMessage(UINT message, WPARAM wParam, LPARAM lParam, LRESULT& result)
{
  switch (message) {
  case WM_MENUSELECT:
    selectedMenu = reinterpret_cast<HMENU>(lParam);
    selectedIsPopup = (HIWORD(wParam) & MF_POPUP) != 0;
    result = 0;
    return true;
  case WM_MOUSEMOVE: {
    const int index = TitleAt(ToDip(GET_X_LPARAM(lParam)), ToDip(GET_Y_LPARAM(lParam)));
    if (!keyboard && index != hotIndex) {
      hotIndex = index;
      Invalidate();
    }
    return false;
  }
  case WM_MOUSELEAVE:
    if (!keyboard && openIndex < 0) {
      hotIndex = -1;
      Invalidate();
    }
    return false;
  case WM_LBUTTONDOWN: {
    const int index = TitleAt(ToDip(GET_X_LPARAM(lParam)), ToDip(GET_Y_LPARAM(lParam)));
    if (index >= 0) Track(index, false);
    result = 0;
    return true;
  }
  case WM_GETDLGCODE:
    result = DLGC_WANTALLKEYS;
    return true;
  case WM_KEYDOWN:
  case WM_SYSKEYDOWN: {
    if (!keyboard) return false;
    const int count = static_cast<int>(titles.size());
    switch (wParam) {
    case VK_LEFT: hotIndex = (hotIndex + count - 1) % count; Invalidate(); break;
    case VK_RIGHT: hotIndex = (hotIndex + 1) % count; Invalidate(); break;
    case VK_RETURN:
    case VK_DOWN:
    case VK_UP: Track(hotIndex, true); break;
    case VK_ESCAPE:
    case VK_MENU:
    case VK_F10: ExitKeyboardMode(); break;
    default: return false;
    }
    result = 0;
    return true;
  }
  case WM_CHAR:
  case WM_SYSCHAR: {
    if (!keyboard) return false;
    const int index = MnemonicIndex(static_cast<wchar_t>(wParam));
    if (index >= 0) OpenByIndex(index);
    else MessageBeep(0);
    result = 0;
    return true;
  }
  case WM_KILLFOCUS:
    if (openIndex < 0) ExitKeyboardMode();
    return false;
  }
  return false;
}

} // namespace wplayer
