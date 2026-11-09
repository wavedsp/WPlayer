/************************************************************************
 *
 *  WPlayer - Shared Helpers
 *
 *  FILE:      util.cpp
 *
 *  PURPOSE:   String, path and error helpers. See util.h.
 *
 *  Update:    2026.11 Native Win32 port (2.0.0)
 *
 ************************************************************************/

#include "util.h"

#include <objbase.h>

#include <algorithm>
#include <charconv>
#include <cstring>
#include <cwctype>

namespace wplayer {

// ===================== Strings =======================

/*****************************************************************************
 * Widen
 *
 * UTF-8 to UTF-16. Invalid sequences become U+FFFD instead of failing, since
 * the input is file content (settings, metadata) that may be damaged.
 *
 *****************************************************************************/
std::wstring Widen(std::string_view utf8)
{
  if (utf8.empty()) return {};
  const int length = MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), nullptr, 0);
  std::wstring result(static_cast<size_t>(length), L'\0');
  MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), result.data(), length);
  return result;
}

/*****************************************************************************
 * Narrow
 *
 * UTF-16 to UTF-8, the encoding of settings.json and the playlist files.
 *
 *****************************************************************************/
std::string Narrow(std::wstring_view text)
{
  if (text.empty()) return {};
  const int length = WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0, nullptr, nullptr);
  std::string result(static_cast<size_t>(length), '\0');
  WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), result.data(), length, nullptr, nullptr);
  return result;
}

/*****************************************************************************
 * EqualsIgnoreCase
 *
 * .NET's OrdinalIgnoreCase: simple upper-casing per UTF-16 unit, no locale.
 *
 *****************************************************************************/
bool EqualsIgnoreCase(std::wstring_view a, std::wstring_view b)
{
  if (a.size() != b.size()) return false;
  if (a.empty()) return true;
  return CompareStringOrdinal(a.data(), static_cast<int>(a.size()), b.data(), static_cast<int>(b.size()), TRUE) == CSTR_EQUAL;
}

bool EndsWithIgnoreCase(std::wstring_view text, std::wstring_view suffix)
{
  return text.size() >= suffix.size() && EqualsIgnoreCase(text.substr(text.size() - suffix.size()), suffix);
}

static std::wstring MapCase(std::wstring_view text, DWORD flags)
{
  if (text.empty()) return {};
  std::wstring result(text.size(), L'\0');
  LCMapStringEx(LOCALE_NAME_INVARIANT, flags, text.data(), static_cast<int>(text.size()),
    result.data(), static_cast<int>(result.size()), nullptr, nullptr, 0);
  return result;
}

std::wstring ToUpperInvariant(std::wstring_view text) { return MapCase(text, LCMAP_UPPERCASE); }
std::wstring ToLowerInvariant(std::wstring_view text) { return MapCase(text, LCMAP_LOWERCASE); }

std::wstring FormatThousands(uint64_t value)
{
  std::wstring digits = std::to_wstring(value);
  std::wstring result;
  for (size_t i = 0; i < digits.size(); ++i) {
    if (i > 0 && (digits.size() - i) % 3 == 0) result += L',';
    result += digits[i];
  }
  return result;
}

/*****************************************************************************
 * FormatDouble
 *
 * Shortest text that reads back as the same double, with .NET's upper-case
 * exponent, so settings.json numbers match what System.Text.Json wrote.
 *
 *****************************************************************************/
std::wstring FormatDouble(double value)
{
  char buffer[64];
  const auto result = std::to_chars(buffer, buffer + sizeof(buffer), value);
  std::string text(buffer, result.ptr);
  std::replace(text.begin(), text.end(), 'e', 'E');
  return Widen(text);
}

// char.IsWhiteSpace, which string.Trim() used in 1.x.
bool IsWhiteSpace(wchar_t c)
{
  return (c >= 0x09 && c <= 0x0D) || c == 0x20 || c == 0x85 || c == 0xA0 || c == 0x1680 ||
    (c >= 0x2000 && c <= 0x200A) || c == 0x2028 || c == 0x2029 || c == 0x202F || c == 0x205F || c == 0x3000;
}

std::wstring Trim(std::wstring_view text)
{
  size_t first = 0, last = text.size();
  while (first < last && IsWhiteSpace(text[first])) ++first;
  while (last > first && IsWhiteSpace(text[last - 1])) --last;
  return std::wstring(text.substr(first, last - first));
}

// ===================== Paths =======================

/*****************************************************************************
 * FullPath
 *
 * Path.GetFullPath: resolves relative parts against the current directory.
 * Throws for an empty or malformed path, as .NET did.
 *
 *****************************************************************************/
std::wstring FullPath(std::wstring_view path)
{
  if (path.empty()) throw AppError(L"The path is empty.", AppError::Kind::Argument);
  const std::wstring input(path);
  const DWORD length = GetFullPathNameW(input.c_str(), 0, nullptr, nullptr);
  if (length == 0) throw AppError(L"The path is not valid: " + input, AppError::Kind::Argument);
  std::wstring result(length, L'\0');
  const DWORD written = GetFullPathNameW(input.c_str(), length, result.data(), nullptr);
  result.resize(written);
  return result;
}

std::wstring FileName(std::wstring_view path)
{
  const auto slash = path.find_last_of(L"\\/:");
  return std::wstring(slash == std::wstring_view::npos ? path : path.substr(slash + 1));
}

/*****************************************************************************
 * DirectoryName
 *
 * Path.GetDirectoryName for full paths: "C:\a\b.png" -> "C:\a",
 * "C:\a" -> "C:\", "C:\" -> "" (no parent).
 *
 *****************************************************************************/
std::wstring DirectoryName(std::wstring_view path)
{
  const auto slash = path.find_last_of(L"\\/");
  if (slash == std::wstring_view::npos) return {};
  if (slash + 1 == path.size() && (slash == 2 && path.size() == 3 && path[1] == L':')) return {};
  if (slash == 2 && path[1] == L':') return std::wstring(path.substr(0, 3));
  // UNC share root "\\server\share" has no parent
  if (path.size() > 2 && path[0] == L'\\' && path[1] == L'\\') {
    const auto server = path.find_first_of(L"\\/", 2);
    if (server == std::wstring_view::npos || server >= slash) return {};
  }
  return std::wstring(path.substr(0, slash));
}

std::wstring Extension(std::wstring_view path)
{
  const std::wstring name = FileName(path);
  const auto dot = name.find_last_of(L'.');
  return dot == std::wstring::npos ? std::wstring() : name.substr(dot);
}

std::wstring CombinePath(std::wstring_view directory, std::wstring_view name)
{
  std::wstring result(directory);
  if (!result.empty() && result.back() != L'\\' && result.back() != L'/') result += L'\\';
  result += name;
  return result;
}

std::wstring TrimEndingSeparator(std::wstring_view path)
{
  std::wstring result(path);
  while (result.size() > 3 && (result.back() == L'\\' || result.back() == L'/')) result.pop_back();
  return result;
}

bool DirectoryExists(const std::wstring& path)
{
  const DWORD attributes = GetFileAttributesW(path.c_str());
  return attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
}

bool FileExists(const std::wstring& path)
{
  const DWORD attributes = GetFileAttributesW(path.c_str());
  return attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_DIRECTORY) == 0;
}

std::wstring ExecutableDirectory()
{
  std::wstring path(MAX_PATH, L'\0');
  for (;;) {
    const DWORD length = GetModuleFileNameW(nullptr, path.data(), static_cast<DWORD>(path.size()));
    if (length < path.size()) {
      path.resize(length);
      break;
    }
    path.resize(path.size() * 2);
  }
  return DirectoryName(path);
}

// ===================== Win32 =======================

std::wstring SystemMessage(DWORD error)
{
  wchar_t* buffer = nullptr;
  const DWORD length = FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS,
    nullptr, error, 0, reinterpret_cast<wchar_t*>(&buffer), 0, nullptr);
  std::wstring text = length ? Trim(std::wstring_view(buffer, length)) : L"Error " + std::to_wstring(error) + L".";
  LocalFree(buffer);
  return text;
}

void ThrowFileError(DWORD error, const std::wstring& path)
{
  switch (error) {
  case ERROR_FILE_NOT_FOUND:
    throw AppError(L"Could not find file '" + path + L"'.", AppError::Kind::NotFound);
  case ERROR_PATH_NOT_FOUND:
  case ERROR_INVALID_NAME:
  case ERROR_BAD_NETPATH:
  case ERROR_DIRECTORY:
    throw AppError(L"Could not find a part of the path '" + path + L"'.", AppError::Kind::NotFound);
  case ERROR_ACCESS_DENIED:
    throw AppError(L"Access to the path '" + path + L"' is denied.");
  case ERROR_SHARING_VIOLATION:
  case ERROR_LOCK_VIOLATION:
    throw AppError(L"The process cannot access the file '" + path + L"' because it is being used by another process.");
  default:
    throw AppError(SystemMessage(error) + L" : '" + path + L"'");
  }
}

// ===================== Paths (continued) =======================

/*****************************************************************************
 * IsPathFullyQualified
 *
 * Path.IsPathFullyQualified: a drive letter followed by a separator, or a
 * UNC/device prefix. "C:foo" and "\foo" are relative to some current state.
 *
 *****************************************************************************/
bool IsPathFullyQualified(std::wstring_view path)
{
  auto separator = [](wchar_t c) { return c == L'\\' || c == L'/'; };
  if (path.size() >= 2 && separator(path[0])) return separator(path[1]) || path[1] == L'?';
  return path.size() >= 3 && iswalpha(path[0]) && path[1] == L':' && separator(path[2]);
}

std::wstring ChangeExtension(std::wstring_view path, std::wstring_view extension)
{
  const std::wstring current = Extension(path);
  std::wstring result(path.substr(0, path.size() - current.size()));
  return result + std::wstring(extension);
}

std::wstring FileNameWithoutExtension(std::wstring_view path)
{
  const std::wstring name = FileName(path);
  return name.substr(0, name.size() - Extension(name).size());
}

// ===================== Files =======================

std::string ReadFileBytes(const std::wstring& path, uint64_t maxBytes)
{
  UniqueHandle file(CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
    nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr));
  if (file.get() == INVALID_HANDLE_VALUE) {
    const DWORD error = GetLastError();
    file.release();
    ThrowFileError(error, path);
  }
  LARGE_INTEGER size{};
  const BOOL sized = GetFileSizeEx(file.get(), &size);
  if (!sized) ThrowFileError(GetLastError(), path);
  if (static_cast<uint64_t>(size.QuadPart) > maxBytes || size.QuadPart > 0x7FFFFFFF) {
    throw AppError(L"The file is too large: '" + path + L"'", AppError::Kind::InvalidData);
  }
  std::string data(static_cast<size_t>(size.QuadPart), '\0');
  size_t total = 0;
  while (total < data.size()) {
    DWORD read = 0;
    const BOOL ok = ReadFile(file.get(), data.data() + total, static_cast<DWORD>(data.size() - total), &read, nullptr);
    if (!ok) ThrowFileError(GetLastError(), path);
    if (read == 0) break;
    total += read;
  }
  data.resize(total);
  return data;
}

static void WriteHandle(HANDLE file, std::string_view bytes, const std::wstring& path)
{
  size_t total = 0;
  while (total < bytes.size()) {
    const DWORD chunk = static_cast<DWORD>(std::min<size_t>(bytes.size() - total, 1u << 30));
    DWORD written = 0;
    const BOOL ok = WriteFile(file, bytes.data() + total, chunk, &written, nullptr);
    if (!ok) ThrowFileError(GetLastError(), path);
    total += written;
  }
  const BOOL flushed = FlushFileBuffers(file);
  if (!flushed) ThrowFileError(GetLastError(), path);
}

void WriteNewFile(const std::wstring& path, std::string_view bytes)
{
  UniqueHandle file(CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr));
  if (file.get() == INVALID_HANDLE_VALUE) {
    const DWORD error = GetLastError();
    file.release();
    if (error == ERROR_FILE_EXISTS) throw AppError(L"The file '" + path + L"' already exists.");
    ThrowFileError(error, path);
  }
  WriteHandle(file.get(), bytes, path);
}

void WriteFileAtomic(const std::wstring& path, std::string_view bytes)
{
  const std::wstring temporary = path + L"." + GuidCompact(NewGuid()) + L".tmp";
  struct Cleanup {
    const std::wstring& file;
    ~Cleanup() { DeleteFileW(file.c_str()); }
  } cleanup{ temporary };
  WriteNewFile(temporary, bytes);
  const BOOL moved = MoveFileExW(temporary.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH);
  if (!moved) ThrowFileError(GetLastError(), path);
}

uint64_t FileSize(const std::wstring& path)
{
  WIN32_FILE_ATTRIBUTE_DATA data{};
  const BOOL ok = GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &data);
  if (!ok) ThrowFileError(GetLastError(), path);
  return (static_cast<uint64_t>(data.nFileSizeHigh) << 32) | data.nFileSizeLow;
}

// ===================== GUIDs =======================

GUID NewGuid()
{
  GUID id{};
  const HRESULT hr = CoCreateGuid(&id);
  if (FAILED(hr)) throw AppError(L"Could not create a unique identifier.");
  return id;
}

bool IsEmptyGuid(const GUID& id)
{
  return id == GUID{};
}

std::wstring GuidText(const GUID& id)
{
  wchar_t buffer[40];
  swprintf_s(buffer, L"%08lx-%04hx-%04hx-%02x%02x-%02x%02x%02x%02x%02x%02x", id.Data1, id.Data2, id.Data3,
    id.Data4[0], id.Data4[1], id.Data4[2], id.Data4[3], id.Data4[4], id.Data4[5], id.Data4[6], id.Data4[7]);
  return buffer;
}

std::wstring GuidCompact(const GUID& id)
{
  std::wstring text = GuidText(id);
  std::erase(text, L'-');
  return text;
}

/*****************************************************************************
 * ParseGuid
 *
 * STJ reads Guid properties only in the 36-character "D" form; anything
 * else is a conversion error, so accepting more here would let 2.0 write
 * files 1.x refuses.
 *
 *****************************************************************************/
std::optional<GUID> ParseGuid(std::wstring_view text)
{
  if (text.size() != 36) return std::nullopt;
  unsigned char bytes[16]{};
  size_t out = 0;
  for (size_t i = 0; i < 36; ++i) {
    if (i == 8 || i == 13 || i == 18 || i == 23) {
      if (text[i] != L'-') return std::nullopt;
      continue;
    }
    const wchar_t c = text[i];
    int nibble = 0;
    if (c >= L'0' && c <= L'9') nibble = c - L'0';
    else if (c >= L'a' && c <= L'f') nibble = c - L'a' + 10;
    else if (c >= L'A' && c <= L'F') nibble = c - L'A' + 10;
    else return std::nullopt;
    bytes[out / 2] = static_cast<unsigned char>((bytes[out / 2] << 4) | nibble);
    ++out;
  }
  GUID id{};
  id.Data1 = (static_cast<unsigned long>(bytes[0]) << 24) | (bytes[1] << 16) | (bytes[2] << 8) | bytes[3];
  id.Data2 = static_cast<unsigned short>((bytes[4] << 8) | bytes[5]);
  id.Data3 = static_cast<unsigned short>((bytes[6] << 8) | bytes[7]);
  memcpy(id.Data4, bytes + 8, 8);
  return id;
}

size_t GuidHash::operator()(const GUID& id) const noexcept
{
  uint64_t parts[2];
  memcpy(parts, &id, sizeof(parts));
  return std::hash<uint64_t>()(parts[0] ^ (parts[1] * 0x9E3779B97F4A7C15ull));
}

} // namespace wplayer
