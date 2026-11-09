/************************************************************************
 *
 *  WPlayer - Shared Helpers
 *
 *  FILE:      util.h
 *
 *  PURPOSE:   Small string, path and error helpers used by every part of
 *             the program. Paths are UTF-16 std::wstring throughout, and
 *             comparisons that the 1.x code made with OrdinalIgnoreCase
 *             use CompareStringOrdinal so both versions agree on which
 *             paths are "the same file".
 *
 *  Update:    2026.11 Native Win32 port (2.0.0)
 *
 ************************************************************************/

#pragma once

#include <windows.h>
#include <atomic>
#include <cstdint>
#include <exception>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace wplayer {

// ===================== Errors =======================

// An operation failure whose message is shown to the user as it is, the way
// 1.x showed Exception.Message in the status line.
class AppError : public std::exception {
public:
  enum class Kind { General, InvalidData, NotFound, NotSupported, Argument, Busy };
  explicit AppError(std::wstring message, Kind kind = Kind::General) : text(std::move(message)), category(kind) {}
  const std::wstring& Message() const noexcept { return text; }
  Kind Category() const noexcept { return category; }
  const char* what() const noexcept override { return "WPlayer error"; }
private:
  std::wstring text;
  Kind category;
};

// Thrown when a CancelToken fires; callers drop the result silently.
struct Cancelled : std::exception {
  const char* what() const noexcept override { return "cancelled"; }
};

// A shared flag that replaces .NET's CancellationTokenSource. The owner keeps
// the shared_ptr, workers poll it.
using CancelToken = std::shared_ptr<std::atomic<bool>>;
inline CancelToken NewCancelToken() { return std::make_shared<std::atomic<bool>>(false); }
inline void ThrowIfCancelled(const CancelToken& token) {
  if (token && token->load()) throw Cancelled();
}

// ===================== Strings =======================

std::wstring Widen(std::string_view utf8);
std::string Narrow(std::wstring_view text);
bool EqualsIgnoreCase(std::wstring_view a, std::wstring_view b);
bool EndsWithIgnoreCase(std::wstring_view text, std::wstring_view suffix);
std::wstring ToUpperInvariant(std::wstring_view text);
std::wstring ToLowerInvariant(std::wstring_view text);
std::wstring FormatThousands(uint64_t value);   // "1,234,567" as .NET's N0
std::wstring FormatDouble(double value);        // shortest round-trip, as .NET's ToString()
bool IsWhiteSpace(wchar_t c);
std::wstring Trim(std::wstring_view text);

// ===================== Paths =======================

std::wstring FullPath(std::wstring_view path);
std::wstring FileName(std::wstring_view path);
std::wstring DirectoryName(std::wstring_view path);   // empty for a root
std::wstring Extension(std::wstring_view path);       // including the dot
std::wstring CombinePath(std::wstring_view directory, std::wstring_view name);
std::wstring TrimEndingSeparator(std::wstring_view path);
bool DirectoryExists(const std::wstring& path);
bool FileExists(const std::wstring& path);
std::wstring ExecutableDirectory();
bool IsPathFullyQualified(std::wstring_view path);
std::wstring ChangeExtension(std::wstring_view path, std::wstring_view extension);
std::wstring FileNameWithoutExtension(std::wstring_view path);

// ===================== Files =======================

// Reads a whole file; files larger than maxBytes are rejected before reading.
std::string ReadFileBytes(const std::wstring& path, uint64_t maxBytes = UINT64_MAX);
// Writes a unique sibling temporary file, flushes it and moves it over path,
// so readers never observe half a document (1.x's WriteAtomic).
void WriteFileAtomic(const std::wstring& path, std::string_view bytes);
// Writes a new file; fails if it already exists.
void WriteNewFile(const std::wstring& path, std::string_view bytes);
uint64_t FileSize(const std::wstring& path);

// ===================== GUIDs =======================

GUID NewGuid();
bool IsEmptyGuid(const GUID& id);
std::wstring GuidText(const GUID& id);        // "D" format, lower case
std::wstring GuidCompact(const GUID& id);     // "N" format, lower case
std::optional<GUID> ParseGuid(std::wstring_view text);
struct GuidHash {
  size_t operator()(const GUID& id) const noexcept;
};
// ===================== Win32 =======================

std::wstring SystemMessage(DWORD error);
// The message .NET would have used for a failed file system call, so status
// lines read the same as in 1.x.
[[noreturn]] void ThrowFileError(DWORD error, const std::wstring& path);

// Closes a handle when it leaves scope.
struct HandleCloser {
  void operator()(HANDLE handle) const noexcept {
    if (handle && handle != INVALID_HANDLE_VALUE) CloseHandle(handle);
  }
};
using UniqueHandle = std::unique_ptr<void, HandleCloser>;

} // namespace wplayer
