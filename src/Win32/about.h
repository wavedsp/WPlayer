/************************************************************************
 *
 *  WPlayer - About dialog
 *
 *  FILE:      about.h
 *
 *  PURPOSE:   The modal "About WPlayer" window (1.x AboutDialog.cs).
 *
 *  Update:    2026.11 Native Win32 port (2.0.0)
 *
 ************************************************************************/

#pragma once

#include <windows.h>

#include <string>

namespace wplayer {

// library is the .wplayer folder shown on the last line.
void ShowAbout(HWND owner, const std::wstring& library);

} // namespace wplayer
