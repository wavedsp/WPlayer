/************************************************************************
 *
 *  WPlayer - WinSap launcher
 *
 *  FILE:      winsap.h
 *
 *  PURPOSE:   Locates WinSap next to WPlayer, in a sibling development
 *             checkout or at the configured path, and opens a file in it.
 *             A port of WinsapLauncher.cs.
 *
 *  Update:    2026.11 Native Win32 port (2.0.0)
 *
 ************************************************************************/

#pragma once

#include <optional>
#include <string>

namespace wplayer::WinsapLauncher {

// `baseDirectory` and `currentDirectory` default to the executable's
// directory and the process's current directory; tests pass their own.
std::optional<std::wstring> FindExecutable(const std::wstring& configured, std::wstring baseDirectory = {},
  std::wstring currentDirectory = {});

// Starts `executable` in the file's folder with the bare file name as its
// argument, as 1.x does, so WinSap reports the original name.
void Launch(const std::wstring& executable, const std::wstring& filePath);

} // namespace wplayer::WinsapLauncher
