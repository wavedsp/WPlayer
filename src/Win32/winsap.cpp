/************************************************************************
 *
 *  WPlayer - WinSap launcher
 *
 *  FILE:      winsap.cpp
 *
 *  PURPOSE:   WinSap discovery and process start.
 *
 *  Update:    2026.11 Native Win32 port (2.0.0)
 *
 ************************************************************************/

#include "winsap.h"

#include "util.h"

#include <windows.h>

#include <vector>

namespace wplayer::WinsapLauncher {

/*****************************************************************************
 * FindExecutable
 *
 * The ancestor walk finds `<install>\WinSap\winsap.exe` beside the WPlayer
 * folder in the installed layout and `wavedsp\winsap\bin\...` from a
 * development build.
 *
 *****************************************************************************/
std::optional<std::wstring> FindExecutable(const std::wstring& configured, std::wstring baseDirectory,
  std::wstring currentDirectory)
{
  if (!configured.empty() && FileExists(configured)) return configured;
  if (baseDirectory.empty()) baseDirectory = ExecutableDirectory();
  if (currentDirectory.empty()) {
    wchar_t buffer[MAX_PATH * 4]{};
    const DWORD length = GetCurrentDirectoryW(static_cast<DWORD>(std::size(buffer)), buffer);
    if (length > 0 && length < std::size(buffer)) currentDirectory.assign(buffer, length);
  }
  std::vector<std::wstring> directories{ baseDirectory, currentDirectory };
  std::wstring ancestor = TrimEndingSeparator(FullPath(baseDirectory));
  while (!ancestor.empty()) {
    directories.push_back(CombinePath(ancestor, L"winsap"));
    ancestor = DirectoryName(ancestor);
  }
  std::vector<std::wstring> seen;
  for (const std::wstring& directory : directories) {
    if (directory.empty()) continue;
    const std::wstring normalized = TrimEndingSeparator(directory);
    bool duplicate = false;
    for (const std::wstring& previous : seen) duplicate = duplicate || EqualsIgnoreCase(previous, normalized);
    if (duplicate) continue;
    seen.push_back(normalized);
    for (const wchar_t* relative : { L"winsap.exe",
#if defined(_M_ARM64)
           // A native WinSap first; Windows on ARM also runs the x64 build under emulation.
           L"bin\\arm64\\Release\\winsap.exe", L"bin\\arm64\\Debug\\winsap.exe",
#endif
           L"bin\\x64\\Release\\winsap.exe", L"bin\\x64\\Debug\\winsap.exe",
           L"bin\\x86\\Release\\winsap32.exe" }) {
      const std::wstring candidate = CombinePath(normalized, relative);
      if (FileExists(candidate)) return candidate;
    }
  }
  return std::nullopt;
}

void Launch(const std::wstring& executable, const std::wstring& filePath)
{
  const std::wstring original = FullPath(filePath);
  const std::wstring directory = DirectoryName(original);
  std::wstring commandLine = L"\"" + executable + L"\" \"" + FileName(original) + L"\"";
  STARTUPINFOW startup{ sizeof(startup) };
  PROCESS_INFORMATION process{};
  const BOOL started = CreateProcessW(executable.c_str(), commandLine.data(), nullptr, nullptr, FALSE, 0, nullptr,
    directory.empty() ? nullptr : directory.c_str(), &startup, &process);
  if (!started) {
    const DWORD error = GetLastError();
    throw AppError(L"Could not start WinSap: " + SystemMessage(error));
  }
  CloseHandle(process.hThread);
  CloseHandle(process.hProcess);
}

} // namespace wplayer::WinsapLauncher
