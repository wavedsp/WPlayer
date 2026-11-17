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

void ShowAbout(HWND owner);

// The Help Topics window: how to use WPlayer and its keys. library is the
// .wplayer folder.
void ShowHelpTopics(HWND owner, const std::wstring& library);

} // namespace wplayer
