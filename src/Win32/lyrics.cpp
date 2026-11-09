/************************************************************************
 *
 *  WPlayer - Lyrics
 *
 *  FILE:      lyrics.cpp
 *
 *  PURPOSE:   See lyrics.h. The LRC grammar is 1.x's regular expressions
 *             written out as small scanners: consecutive [m:ss.xx] tags at
 *             the start of a line, <m:ss.xx> word tags removed from the
 *             text, an [offset:ms] header, and the standard ID tags
 *             skipped.
 *
 *  Update:    2026.11 Native Win32 port (2.0.0)
 *
 ************************************************************************/

#include "lyrics.h"
#include "models.h"

#include <shobjidl.h>
#include <propkey.h>
#include <propvarutil.h>

#include <algorithm>
#include <cmath>
#include <mutex>

namespace wplayer {

// ===================== Document =======================

bool LyricsDocument::IsTimed() const
{
  return std::any_of(lines.begin(), lines.end(), [](const LyricLine& line) { return line.seconds.has_value(); });
}

int LyricsDocument::FindLine(double seconds) const
{
  int low = 0, high = static_cast<int>(lines.size()) - 1, found = -1;
  while (low <= high) {
    const int middle = low + (high - low) / 2;
    const auto& start = lines[static_cast<size_t>(middle)].seconds;
    if (start && *start <= seconds) {
      found = middle;
      low = middle + 1;
    } else {
      high = middle - 1;
    }
  }
  return found;
}

// ===================== Parsing =======================

namespace {

[[noreturn]] void Invalid(const wchar_t* message)
{
  throw AppError(message, AppError::Kind::InvalidData);
}

bool IsDigit(wchar_t c) { return c >= L'0' && c <= L'9'; }

/*****************************************************************************
 * MatchTimeTag
 *
 * [([0-9]{1,5}):([0-5][0-9])(?:[.:]([0-9]{1,3}))?] (with the given brackets)
 * at position; returns the tag length, or 0 if there is none, and the time.
 *
 *****************************************************************************/
size_t MatchTimeTag(std::wstring_view line, size_t position, wchar_t open, wchar_t close, double& seconds)
{
  size_t i = position;
  if (i >= line.size() || line[i] != open) return 0;
  ++i;
  long long minutes = 0;
  size_t digits = 0;
  while (i < line.size() && IsDigit(line[i]) && digits < 5) { minutes = minutes * 10 + (line[i] - L'0'); ++i; ++digits; }
  if (digits == 0 || i >= line.size() || line[i] != L':') return 0;
  ++i;
  if (i + 2 > line.size() || line[i] < L'0' || line[i] > L'5' || !IsDigit(line[i + 1])) return 0;
  const int secondsPart = (line[i] - L'0') * 10 + (line[i + 1] - L'0');
  i += 2;
  double fraction = 0;
  if (i < line.size() && (line[i] == L'.' || line[i] == L':')) {
    size_t j = i + 1;
    std::wstring text = L"0.";
    while (j < line.size() && IsDigit(line[j]) && text.size() < 5) text += line[j++];
    if (text.size() > 2 && j < line.size() && line[j] == close) {
      fraction = _wtof(text.c_str());
      seconds = static_cast<double>(minutes * 60 + secondsPart) + fraction;
      return j + 1 - position;
    }
    return 0;
  }
  if (i >= line.size() || line[i] != close) return 0;
  seconds = static_cast<double>(minutes * 60 + secondsPart);
  return i + 1 - position;
}

// ^\[(?:ar|al|ti|au|by|re|ve|length|offset):.*\]\s*$, ignoring case; the line is already trimmed.
bool IsMetadataTag(std::wstring_view line)
{
  static const wchar_t* const names[] = { L"ar", L"al", L"ti", L"au", L"by", L"re", L"ve", L"length", L"offset" };
  if (line.size() < 2 || line[0] != L'[' || line.back() != L']') return false;
  for (const wchar_t* name : names) {
    const size_t length = wcslen(name);
    const bool matches = line.size() >= length + 3 && EqualsIgnoreCase(line.substr(1, length), name) && line[length + 1] == L':';
    if (matches) return true;
  }
  return false;
}

std::wstring RemoveWordTags(std::wstring_view text)
{
  std::wstring result;
  size_t i = 0;
  while (i < text.size()) {
    double ignored = 0;
    const size_t length = MatchTimeTag(text, i, L'<', L'>', ignored);
    if (length > 0) { i += length; continue; }
    result += text[i++];
  }
  return result;
}

// double.TryParse with NumberStyles.AllowLeadingSign: an optional sign and digits only.
std::optional<double> ParseOffset(std::wstring_view text)
{
  size_t i = 0;
  if (i < text.size() && (text[i] == L'+' || text[i] == L'-')) ++i;
  if (i == text.size()) return std::nullopt;
  for (size_t j = i; j < text.size(); ++j) {
    if (!IsDigit(text[j])) return std::nullopt;
  }
  const double value = _wtof(std::wstring(text).c_str());
  if (!std::isfinite(value)) return std::nullopt;
  return value;
}

} // namespace

LyricsDocument Lyrics::Parse(std::wstring_view text, std::wstring source)
{
  if (text.size() > MaximumBytes) Invalid(L"The embedded lyrics exceed the text limit.");
  size_t begin = 0, end = text.size();
  while (begin < end && (text[begin] == L'\0' || text[begin] == 0xFEFF)) ++begin;
  while (end > begin && (text[end - 1] == L'\0' || text[end - 1] == 0xFEFF)) --end;
  std::wstring normalized;
  normalized.reserve(end - begin);
  for (size_t i = begin; i < end; ++i) {
    if (text[i] == L'\r') {
      normalized += L'\n';
      if (i + 1 < end && text[i + 1] == L'\n') ++i;
    } else {
      normalized += text[i];
    }
  }
  std::vector<LyricLine> timed, plain;
  double offset = 0;
  size_t start = 0;
  for (;;) {
    const size_t newline = normalized.find(L'\n', start);
    const std::wstring line = Trim(std::wstring_view(normalized).substr(start, newline == std::wstring::npos ? std::wstring::npos : newline - start));
    const bool isOffset = line.size() >= 9 && EqualsIgnoreCase(std::wstring_view(line).substr(0, 8), L"[offset:") && line.back() == L']';
    double first = 0;
    if (isOffset) {
      const auto milliseconds = ParseOffset(std::wstring_view(line).substr(8, line.size() - 9));
      if (!milliseconds) Invalid(L"Invalid LRC timing offset.");
      offset = *milliseconds / 1000;
    } else if (MatchTimeTag(line, 0, L'[', L']', first) > 0) {
      std::vector<double> times;
      size_t position = 0;
      double time = 0;
      for (size_t length = MatchTimeTag(line, 0, L'[', L']', time); length > 0; length = MatchTimeTag(line, position, L'[', L']', time)) {
        times.push_back(time);
        position += length;
      }
      const std::wstring words = RemoveWordTags(std::wstring_view(line).substr(position));
      for (double t : times) timed.push_back({ t, words });
    } else if (!IsMetadataTag(line) && !line.empty()) {
      if (line[0] == L'[' && line.size() > 1 && IsDigit(line[1])) Invalid(L"Invalid LRC timestamp.");
      plain.push_back({ std::nullopt, line });
    }
    if (timed.size() + plain.size() > MaximumLines) Invalid(L"The lyrics contain too many lines.");
    if (newline == std::wstring::npos) break;
    start = newline + 1;
  }
  LyricsDocument document;
  document.source = std::move(source);
  if (!timed.empty()) {
    for (auto& line : timed) line.seconds = std::max(0.0, *line.seconds - offset);
    std::stable_sort(timed.begin(), timed.end(), [](const LyricLine& a, const LyricLine& b) { return *a.seconds < *b.seconds; });
    document.lines = std::move(timed);
  } else {
    document.lines = std::move(plain);
  }
  return document;
}

// ===================== Loading =======================

/*****************************************************************************
 * Lyrics::Decode
 *
 * The strict decoders 1.x used throw on malformed input rather than
 * substituting U+FFFD, so a damaged sidecar is reported instead of shown
 * as garbage.
 *
 *****************************************************************************/
std::wstring Lyrics::Decode(const std::string& bytes)
{
  const auto* data = reinterpret_cast<const unsigned char*>(bytes.data());
  const bool little = bytes.size() >= 2 && data[0] == 0xFF && data[1] == 0xFE;
  const bool big = bytes.size() >= 2 && data[0] == 0xFE && data[1] == 0xFF;
  std::wstring text;
  if (little || big) {
    if (bytes.size() % 2 != 0) Invalid(L"Unable to translate bytes at the end of the lyrics file to Unicode.");
    for (size_t i = 2; i < bytes.size(); i += 2) {
      text += static_cast<wchar_t>(little ? data[i] | (data[i + 1] << 8) : (data[i] << 8) | data[i + 1]);
    }
    for (size_t i = 0; i < text.size(); ++i) {
      const bool high = IS_HIGH_SURROGATE(text[i]);
      const bool low = IS_LOW_SURROGATE(text[i]);
      if (high && i + 1 < text.size() && IS_LOW_SURROGATE(text[i + 1])) { ++i; continue; }
      if (high || low) Invalid(L"Unable to translate Unicode character to a valid lyrics character.");
    }
  } else {
    std::string_view utf8 = bytes;
    if (utf8.size() >= 3 && utf8.substr(0, 3) == "\xEF\xBB\xBF") utf8.remove_prefix(3);
    if (!utf8.empty()) {
      const int length = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, utf8.data(), static_cast<int>(utf8.size()), nullptr, 0);
      if (length <= 0) Invalid(L"Unable to translate bytes from the specified code page to Unicode.");
      text.resize(static_cast<size_t>(length));
      MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, utf8.data(), static_cast<int>(utf8.size()), text.data(), length);
    }
  }
  if (text.size() > MaximumBytes) Invalid(L"The lyrics file exceeds the text limit.");
  return text;
}

std::wstring Lyrics::ReadEmbedded(const std::wstring& path)
{
  IPropertyStore* store = nullptr;
  const HRESULT opened = SHGetPropertyStoreFromParsingName(path.c_str(), nullptr, GPS_DEFAULT, IID_PPV_ARGS(&store));
  if (opened == HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND) || opened == HRESULT_FROM_WIN32(ERROR_PATH_NOT_FOUND)) return L"";
  if (FAILED(opened)) throw AppError(SystemMessage(static_cast<DWORD>(opened)));
  PROPVARIANT value;
  PropVariantInit(&value);
  const HRESULT read = store->GetValue(PKEY_Music_Lyrics, &value);
  std::wstring text;
  if (SUCCEEDED(read) && value.vt == VT_LPWSTR && value.pwszVal) text = value.pwszVal;
  PropVariantClear(&value);
  store->Release();
  if (FAILED(read)) throw AppError(SystemMessage(static_cast<DWORD>(read)));
  return text;
}

/*****************************************************************************
 * Lyrics::Load
 *
 * Loads are serialised, as 1.x's gate did, so rapid selection changes do
 * not pile up property-handler work for the same files.
 *
 *****************************************************************************/
LyricsDocument Lyrics::Load(const std::wstring& path, const CancelToken& cancel)
{
  static std::mutex gate;
  ThrowIfCancelled(cancel);
  if (!AudioFiles::IsKnown(path)) return {};
  std::lock_guard lock(gate);
  ThrowIfCancelled(cancel);
  LyricsDocument result;
  try {
    const std::wstring sidecar = ChangeExtension(path, L".lrc");
    WIN32_FILE_ATTRIBUTE_DATA attributes{};
    const BOOL found = GetFileAttributesExW(sidecar.c_str(), GetFileExInfoStandard, &attributes);
    const DWORD error = found ? ERROR_SUCCESS : GetLastError();
    // Only a missing file falls back to embedded lyrics; a missing folder is an error, as in 1.x
    if (error != ERROR_SUCCESS && error != ERROR_FILE_NOT_FOUND) ThrowFileError(error, sidecar);
    if (error == ERROR_SUCCESS) {
      const uint64_t size = (static_cast<uint64_t>(attributes.nFileSizeHigh) << 32) | attributes.nFileSizeLow;
      if (size > MaximumBytes) Invalid(L"The lyrics file exceeds the 2 MiB limit.");
      result = Parse(Decode(ReadFileBytes(sidecar, MaximumBytes)), sidecar);
    } else {
      const std::wstring extension = Extension(path);
      const bool embedded = EqualsIgnoreCase(extension, L".mp3") || EqualsIgnoreCase(extension, L".wma");
      if (embedded) result = Parse(ReadEmbedded(path), L"Embedded lyrics");
    }
  } catch (const AppError& error) {
    result = {};
    result.warning = L"Lyrics could not be loaded: " + error.Message();
  }
  ThrowIfCancelled(cancel);
  return result;
}

} // namespace wplayer
