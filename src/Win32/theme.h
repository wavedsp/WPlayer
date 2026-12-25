/************************************************************************
 *
 *  WPlayer - Appearance
 *
 *  FILE:      theme.h
 *
 *  PURPOSE:   The light and dark palettes and the five accent schemes of
 *             1.x's Appearance.cs, the System/Light/Dark resolution, and
 *             the Windows calls that make the title bar, menus and
 *             scrollbars follow the palette.
 *
 *  Update:    2026.11 Native Win32 port (2.0.0)
 *
 ************************************************************************/

#pragma once

#include "models.h"

#include <windows.h>

namespace wplayer {

// Straight-alpha colour, 0..1 per channel (Direct2D's D2D1_COLOR_F layout).
struct Rgba {
  float r = 0, g = 0, b = 0, a = 1;
  static Rgba Hex(uint32_t rgb);
  COLORREF ToColorRef() const;
};

struct Palette {
  bool dark = false;
  Rgba windowBackground, surface, headerBackground, controlHover, panelBorder, gridLine, text, muted, error;
  Rgba accent, accentHover, accentPressed, selection, accentText;
};

namespace Theme {
// HKCU ...\Themes\Personalize\AppsUseLightTheme == 0.
bool SystemUsesDark();
bool ResolveDark(AppTheme theme, bool systemDark);
Palette Build(bool dark, AccentScheme accent);
// Recomputes the process-wide palette; call again on WM_SETTINGCHANGE.
void Apply(AppTheme theme, AccentScheme accent);
// Only the palette: a plugin must not change the menus of the program it is loaded in.
void SetPalette(bool dark, AccentScheme accent);
const Palette& Current();
// Title bar colours for a top-level window.
void StyleWindow(HWND window);
// Scrollbars of a child window follow the palette.
void StyleScrollbars(HWND window);
// The preferred app mode is process-wide and a theme change can leave it at
// "allow dark", which follows Windows rather than the chosen appearance; every
// menu therefore re-asserts the palette's mode just before it opens.
void ReassertMenuMode();
UINT TrackMenu(HMENU menu, UINT flags, int x, int y, HWND owner, TPMPARAMS* params = nullptr);
}

} // namespace wplayer
