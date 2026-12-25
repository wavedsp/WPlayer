/************************************************************************
 *
 *  WPlayer - Appearance
 *
 *  FILE:      theme.cpp
 *
 *  PURPOSE:   Palette values copied from 1.x's Appearance.cs. Native
 *             popup menus and scrollbars follow dark mode through the
 *             undocumented uxtheme ordinals Explorer itself uses; they
 *             are resolved by ordinal and skipped silently when absent.
 *             The mode is re-asserted before every menu because libmpv
 *             resets it when it creates its video window.
 *
 *  Update:    2026.11 Native Win32 port (2.0.0)
 *
 ************************************************************************/

#include "theme.h"

#include <dwmapi.h>
#include <uxtheme.h>

namespace wplayer {

namespace {

Palette current = Theme::Build(false, AccentScheme::Blue);

// Accent, hover, pressed, light selection, dark selection, dark AccentText.
struct AccentColors {
  uint32_t accent, hover, pressed, lightSelection, darkSelection, darkText;
};

AccentColors Colors(AccentScheme scheme)
{
  switch (scheme) {
  case AccentScheme::Green: return { 0x157347, 0x11623C, 0x0D5031, 0xDCF3E4, 0x203E31, 0x7ED7A5 };
  case AccentScheme::Red: return { 0xC43B3B, 0xAE3030, 0x932727, 0xFCE2E2, 0x542D34, 0xFFAAAA };
  case AccentScheme::Purple: return { 0x7B3FB7, 0x69339F, 0x582989, 0xEEE1FA, 0x413051, 0xD4ABFF };
  case AccentScheme::Grey: return { 0x586575, 0x485463, 0x394553, 0xE3E8EE, 0x3B4552, 0xCED7E3 };
  default: return { 0x2563EB, 0x1D4ED8, 0x1E40AF, 0xDBEAFE, 0x223B62, 0x8DB9FF };
  }
}

// uxtheme ordinal 135: 0 default, 1 allow dark, 2 force dark, 3 force light.
void SetMenuMode(bool dark)
{
  HMODULE uxtheme = GetModuleHandleW(L"uxtheme.dll");
  if (!uxtheme) return;
  using SetPreferredAppMode = int(WINAPI*)(int);
  using FlushMenuThemes = void(WINAPI*)();
  auto setMode = reinterpret_cast<SetPreferredAppMode>(GetProcAddress(uxtheme, MAKEINTRESOURCEA(135)));
  auto flush = reinterpret_cast<FlushMenuThemes>(GetProcAddress(uxtheme, MAKEINTRESOURCEA(136)));
  if (setMode) setMode(dark ? 2 : 3);
  if (flush) flush();
}

} // namespace

Rgba Rgba::Hex(uint32_t rgb)
{
  return { ((rgb >> 16) & 0xFF) / 255.0f, ((rgb >> 8) & 0xFF) / 255.0f, (rgb & 0xFF) / 255.0f, 1.0f };
}

COLORREF Rgba::ToColorRef() const
{
  return RGB(static_cast<BYTE>(r * 255 + 0.5f), static_cast<BYTE>(g * 255 + 0.5f), static_cast<BYTE>(b * 255 + 0.5f));
}

bool Theme::SystemUsesDark()
{
  DWORD value = 1;
  DWORD size = sizeof(value);
  const LSTATUS status = RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
    L"AppsUseLightTheme", RRF_RT_REG_DWORD, nullptr, &value, &size);
  return status == ERROR_SUCCESS && value == 0;
}

bool Theme::ResolveDark(AppTheme theme, bool systemDark)
{
  return theme == AppTheme::Dark || (theme == AppTheme::System && systemDark);
}

/*****************************************************************************
 * Theme::Build
 *
 * Selection and AccentText differ by mode: dark mode uses a muted
 * selection and a lighter accent so text stays readable on #222730.
 *
 *****************************************************************************/
Palette Theme::Build(bool dark, AccentScheme accent)
{
  Palette p;
  p.dark = dark;
  p.windowBackground = Rgba::Hex(dark ? 0x191D24 : 0xF3F4F6);
  p.surface = Rgba::Hex(dark ? 0x222730 : 0xFFFFFF);
  p.headerBackground = Rgba::Hex(dark ? 0x2A303B : 0xF5F6F8);
  p.controlHover = Rgba::Hex(dark ? 0x363E4B : 0xE9EDF3);
  p.panelBorder = Rgba::Hex(dark ? 0x444D5B : 0xD5D9DF);
  p.gridLine = Rgba::Hex(dark ? 0x333B47 : 0xEEF0F3);
  p.text = Rgba::Hex(dark ? 0xF0F3F8 : 0x202A36);
  p.muted = Rgba::Hex(dark ? 0xB5BFCE : 0x586575);
  p.error = Rgba::Hex(dark ? 0xFFABA3 : 0xAE2B20);
  const AccentColors colors = Colors(accent);
  p.accent = Rgba::Hex(colors.accent);
  p.accentHover = Rgba::Hex(colors.hover);
  p.accentPressed = Rgba::Hex(colors.pressed);
  p.selection = Rgba::Hex(dark ? colors.darkSelection : colors.lightSelection);
  p.accentText = Rgba::Hex(dark ? colors.darkText : colors.accent);
  return p;
}

void Theme::Apply(AppTheme theme, AccentScheme accent)
{
  const bool systemDark = theme == AppTheme::System && SystemUsesDark();
  current = Build(ResolveDark(theme, systemDark), accent);
  SetMenuMode(current.dark);
}

void Theme::SetPalette(bool dark, AccentScheme accent)
{
  current = Build(dark, accent);
}

const Palette& Theme::Current()
{
  return current;
}

void Theme::StyleWindow(HWND window)
{
  // 20 = DWMWA_USE_IMMERSIVE_DARK_MODE; the caption colour matches the menu bar like 1.x's Fluent chrome.
  const BOOL dark = current.dark ? TRUE : FALSE;
  DwmSetWindowAttribute(window, 20, &dark, sizeof(dark));
  const COLORREF caption = current.windowBackground.ToColorRef();
  DwmSetWindowAttribute(window, DWMWA_CAPTION_COLOR, &caption, sizeof(caption));
  const COLORREF text = current.text.ToColorRef();
  DwmSetWindowAttribute(window, DWMWA_TEXT_COLOR, &text, sizeof(text));
}

void Theme::StyleScrollbars(HWND window)
{
  SetWindowTheme(window, current.dark ? L"DarkMode_Explorer" : L"Explorer", nullptr);
}

void Theme::ReassertMenuMode()
{
  SetMenuMode(current.dark);
}

UINT Theme::TrackMenu(HMENU menu, UINT flags, int x, int y, HWND owner, TPMPARAMS* params)
{
  ReassertMenuMode();
  return static_cast<UINT>(TrackPopupMenuEx(menu, flags, x, y, owner, params));
}

} // namespace wplayer
