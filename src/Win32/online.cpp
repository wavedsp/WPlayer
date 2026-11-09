/************************************************************************
 *
 *  WPlayer - Online song properties
 *
 *  FILE:      online.cpp
 *
 *  PURPOSE:   Matching rules and the WinHTTP client for LRCLIB, MusicBrainz
 *             and Cover Art Archive. Requests run synchronously on worker
 *             threads; a watchdog closes the request handle on cancellation
 *             or after the 20 second budget, which aborts blocking calls.
 *
 *  Update:    2026.11 Native Win32 port (2.0.0)
 *
 ************************************************************************/

#include "online.h"

#include "editor.h"

#include <icu.h>
#include <winhttp.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <map>
#include <mutex>
#include <regex>
#include <set>
#include <thread>

namespace wplayer {

namespace {

constexpr wchar_t UserAgent[] = L"WPlayer/2.0 (Windows; opt-in song metadata lookup)";
constexpr auto RequestBudget = std::chrono::seconds(20);

std::wstring TrimText(std::wstring_view text)
{
  return Trim(text);
}

// UTF-16 code points with their scalar values, as .NET's EnumerateRunes.
template <typename Visit>
void ForEachCodePoint(std::wstring_view text, Visit visit)
{
  for (size_t i = 0; i < text.size(); i++) {
    UChar32 c = text[i];
    if (IS_HIGH_SURROGATE(text[i]) && i + 1 < text.size() && IS_LOW_SURROGATE(text[i + 1])) {
      c = 0x10000 + ((text[i] - 0xD800) << 10) + (text[i + 1] - 0xDC00);
      i++;
    }
    visit(c);
  }
}

void AppendCodePoint(std::wstring& text, UChar32 c)
{
  if (c < 0x10000) {
    text += static_cast<wchar_t>(c);
    return;
  }
  c -= 0x10000;
  text += static_cast<wchar_t>(0xD800 + (c >> 10));
  text += static_cast<wchar_t>(0xDC00 + (c & 0x3FF));
}

bool IsLetterOrDigit(UChar32 c)
{
  switch (u_charType(c)) {
  case U_UPPERCASE_LETTER:
  case U_LOWERCASE_LETTER:
  case U_TITLECASE_LETTER:
  case U_MODIFIER_LETTER:
  case U_OTHER_LETTER:
  case U_DECIMAL_DIGIT_NUMBER:
    return true;
  default:
    return false;
  }
}

std::wstring Nfkc(std::wstring_view text)
{
  if (text.empty()) return L"";
  int size = NormalizeString(NormalizationKC, text.data(), static_cast<int>(text.size()), nullptr, 0);
  for (int attempt = 0; attempt < 4 && size > 0; attempt++) {
    std::wstring result(static_cast<size_t>(size), L'\0');
    const int written = NormalizeString(NormalizationKC, text.data(), static_cast<int>(text.size()), result.data(), size);
    if (written > 0) {
      result.resize(static_cast<size_t>(written));
      return result;
    }
    if (GetLastError() != ERROR_INSUFFICIENT_BUFFER) break;
    size = -written;
  }
  return std::wstring(text);
}

std::wstring TimeDescription(double seconds)
{
  return TimeText(seconds);
}

// ===================== HTTP =======================

std::wstring HttpMessage(DWORD error)
{
  wchar_t* buffer = nullptr;
  const DWORD length = FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_HMODULE | FORMAT_MESSAGE_FROM_SYSTEM |
    FORMAT_MESSAGE_IGNORE_INSERTS, GetModuleHandleW(L"winhttp.dll"), error, 0, reinterpret_cast<wchar_t*>(&buffer), 0, nullptr);
  std::wstring text = length ? Trim(std::wstring_view(buffer, length)) : L"Network error " + std::to_wstring(error) + L".";
  LocalFree(buffer);
  return text;
}

struct InternetCloser {
  void operator()(HINTERNET handle) const noexcept {
    if (handle) WinHttpCloseHandle(handle);
  }
};
using InternetHandle = std::unique_ptr<void, InternetCloser>;

HINTERNET Session()
{
  static std::once_flag once;
  static HINTERNET session = nullptr;
  std::call_once(once, [] {
    session = WinHttpOpen(UserAgent, WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!session) return;
    DWORD decompression = WINHTTP_DECOMPRESSION_FLAG_ALL;
    WinHttpSetOption(session, WINHTTP_OPTION_DECOMPRESSION, &decompression, sizeof(decompression));
    DWORD protocols = WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_2 | WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_3;
    WinHttpSetOption(session, WINHTTP_OPTION_SECURE_PROTOCOLS, &protocols, sizeof(protocols));
  });
  if (!session) throw AppError(L"The network client could not be started: " + HttpMessage(GetLastError()));
  return session;
}

struct Url {
  std::wstring host;
  std::wstring path;   // path and query
  int port = 0;
  bool https = false;
  bool userInfo = false;
};

std::optional<Url> Crack(std::wstring_view text)
{
  const std::wstring copy(text);
  wchar_t host[256]{}, user[64]{}, password[64]{};
  std::wstring path(copy.size() + 1, L'\0');
  URL_COMPONENTS parts{ sizeof(parts) };
  parts.lpszHostName = host;
  parts.dwHostNameLength = static_cast<DWORD>(std::size(host));
  parts.lpszUserName = user;
  parts.dwUserNameLength = static_cast<DWORD>(std::size(user));
  parts.lpszPassword = password;
  parts.dwPasswordLength = static_cast<DWORD>(std::size(password));
  parts.lpszUrlPath = path.data();
  parts.dwUrlPathLength = static_cast<DWORD>(path.size());
  const BOOL cracked = WinHttpCrackUrl(copy.c_str(), static_cast<DWORD>(copy.size()), 0, &parts);
  if (!cracked) return std::nullopt;
  Url url;
  url.https = parts.nScheme == INTERNET_SCHEME_HTTPS;
  url.host = ToLowerInvariant(std::wstring_view(host, parts.dwHostNameLength));
  url.path.assign(path.c_str(), parts.dwUrlPathLength);
  if (url.path.empty()) url.path = L"/";
  url.port = parts.nPort;
  url.userInfo = parts.dwUserNameLength > 0 || parts.dwPasswordLength > 0;
  return url;
}

std::wstring Resolve(const std::wstring& base, const std::wstring& location)
{
  if (location.rfind(L"https://", 0) == 0 || location.rfind(L"http://", 0) == 0) return location;
  const std::optional<Url> url = Crack(base);
  if (!url) return location;
  const std::wstring origin = std::wstring(url->https ? L"https://" : L"http://") + url->host;
  if (location.rfind(L"//", 0) == 0) return std::wstring(url->https ? L"https:" : L"http:") + location;
  if (!location.empty() && location[0] == L'/') return origin + location;
  const std::wstring directory = url->path.substr(0, url->path.find_last_of(L'/') + 1);
  return origin + directory + location;
}

/*****************************************************************************
 * Watchdog
 *
 * Synchronous WinHTTP calls return as soon as their request handle is
 * closed from another thread; that is how both user cancellation and the
 * overall time budget interrupt a blocked send or read.
 *
 *****************************************************************************/
class Watchdog {
public:
  Watchdog(HINTERNET request, const CancelToken& cancel, std::chrono::steady_clock::time_point deadline)
    : handle(request), token(cancel), until(deadline)
  {
    worker = std::thread([this] { Watch(); });
  }
  ~Watchdog()
  {
    {
      std::lock_guard<std::mutex> lock(gate);
      finished = true;
    }
    wake.notify_all();
    worker.join();
    if (!closed) WinHttpCloseHandle(handle);
  }
  Watchdog(const Watchdog&) = delete;
  Watchdog& operator=(const Watchdog&) = delete;
  bool Fired() const { return closed; }

private:
  void Watch()
  {
    std::unique_lock<std::mutex> lock(gate);
    while (!finished) {
      const bool cancelled = token && token->load();
      if (cancelled || std::chrono::steady_clock::now() >= until) {
        closed = true;
        WinHttpCloseHandle(handle);
        return;
      }
      wake.wait_for(lock, std::chrono::milliseconds(50));
    }
  }
  HINTERNET handle;
  CancelToken token;
  std::chrono::steady_clock::time_point until;
  std::mutex gate;
  std::condition_variable wake;
  bool finished = false;
  std::atomic<bool> closed{ false };
  std::thread worker;
};

[[noreturn]] void ThrowStopped(const CancelToken& cancel)
{
  if (cancel && cancel->load()) throw Cancelled();
  throw TimedOut();
}

void Wait(std::chrono::milliseconds delay, const CancelToken& cancel, std::chrono::steady_clock::time_point deadline)
{
  const auto until = std::chrono::steady_clock::now() + delay;
  while (std::chrono::steady_clock::now() < until) {
    ThrowIfCancelled(cancel);
    if (std::chrono::steady_clock::now() >= deadline) throw TimedOut();
    Sleep(25);
  }
  ThrowIfCancelled(cancel);
}

std::wstring Header(HINTERNET request, DWORD query)
{
  DWORD size = 0;
  WinHttpQueryHeaders(request, query, WINHTTP_HEADER_NAME_BY_INDEX, nullptr, &size, WINHTTP_NO_HEADER_INDEX);
  if (GetLastError() != ERROR_INSUFFICIENT_BUFFER || size == 0) return L"";
  std::wstring value(size / sizeof(wchar_t) + 1, L'\0');
  const BOOL read = WinHttpQueryHeaders(request, query, WINHTTP_HEADER_NAME_BY_INDEX, value.data(), &size, WINHTTP_NO_HEADER_INDEX);
  if (!read) return L"";
  value.resize(size / sizeof(wchar_t));
  return value;
}

// Retry-After is either delta seconds or an HTTP date.
std::chrono::milliseconds RetryAfter(const std::wstring& value)
{
  const std::wstring text = Trim(value);
  if (text.empty()) return std::chrono::milliseconds(0);
  const bool digits = std::all_of(text.begin(), text.end(), [](wchar_t c) { return c >= L'0' && c <= L'9'; });
  if (digits) return std::chrono::milliseconds(std::min<long long>(_wtoll(text.c_str()), 86400) * 1000);
  SYSTEMTIME when{};
  const BOOL parsed = WinHttpTimeToSystemTime(text.c_str(), &when);
  if (!parsed) return std::chrono::milliseconds(0);
  FILETIME target{}, now{};
  SystemTimeToFileTime(&when, &target);
  GetSystemTimeAsFileTime(&now);
  const long long delta = static_cast<long long>((ULARGE_INTEGER{ { target.dwLowDateTime, target.dwHighDateTime } }.QuadPart -
    ULARGE_INTEGER{ { now.dwLowDateTime, now.dwHighDateTime } }.QuadPart)) / 10000;
  return std::chrono::milliseconds(std::max(0LL, delta));
}

[[noreturn]] void ThrowStatus(DWORD status, const std::wstring& reason)
{
  throw AppError(L"Response status code does not indicate success: " + std::to_wstring(status) +
    (reason.empty() ? L"." : L" (" + reason + L")."));
}

/*****************************************************************************
 * Read
 *
 * Redirects are followed by hand so that every hop is checked against the
 * host allow-list; 429 and 503 are retried twice with the server's
 * Retry-After when it is at most 8 seconds.
 *
 *****************************************************************************/
std::optional<std::string> Read(std::wstring url, size_t maximum, bool artwork, const CancelToken& cancel)
{
  const auto deadline = std::chrono::steady_clock::now() + RequestBudget;
  int redirects = 0, retries = 0;
  for (;;) {
    ThrowIfCancelled(cancel);
    if (!OnlineSongs::Allowed(url, artwork)) throw AppError(L"The online service returned an untrusted download location.");
    const Url parts = *Crack(url);
    const InternetHandle connection(WinHttpConnect(Session(), parts.host.c_str(), INTERNET_DEFAULT_HTTPS_PORT, 0));
    if (!connection) throw AppError(HttpMessage(GetLastError()));
    HINTERNET request = WinHttpOpenRequest(connection.get(), L"GET", parts.path.c_str(), nullptr, WINHTTP_NO_REFERER,
      WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE);
    if (!request) throw AppError(HttpMessage(GetLastError()));
    DWORD disable = WINHTTP_DISABLE_REDIRECTS;
    WinHttpSetOption(request, WINHTTP_OPTION_DISABLE_FEATURE, &disable, sizeof(disable));
    Watchdog watchdog(request, cancel, deadline);
    const BOOL sent = WinHttpSendRequest(request, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0);
    const DWORD sendError = sent ? 0 : GetLastError();
    const BOOL received = sent ? WinHttpReceiveResponse(request, nullptr) : FALSE;
    const DWORD receiveError = received ? 0 : GetLastError();
    if (watchdog.Fired()) ThrowStopped(cancel);
    if (!sent) throw AppError(HttpMessage(sendError));
    if (!received) throw AppError(HttpMessage(receiveError));
    DWORD status = 0, size = sizeof(status);
    WinHttpQueryHeaders(request, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX, &status, &size,
      WINHTTP_NO_HEADER_INDEX);
    if (status == 301 || status == 302 || status == 303 || status == 307 || status == 308) {
      if (++redirects > 5) throw AppError(L"The online service returned too many redirects.");
      const std::wstring location = Header(request, WINHTTP_QUERY_LOCATION);
      if (location.empty()) throw AppError(L"The service returned a redirect without a destination.");
      url = Resolve(url, location);
      continue;
    }
    if ((status == 429 || status == 503) && retries < 2) {
      const std::chrono::milliseconds requested = RetryAfter(Header(request, WINHTTP_QUERY_RETRY_AFTER));
      std::chrono::milliseconds delay(1100 * ++retries);
      if (requested > delay) delay = requested;
      if (delay > std::chrono::seconds(8)) ThrowStatus(status, Header(request, WINHTTP_QUERY_STATUS_TEXT));
      Wait(delay, cancel, deadline);
      continue;
    }
    if (artwork && status == 404) return std::nullopt;
    if (status < 200 || status > 299) ThrowStatus(status, Header(request, WINHTTP_QUERY_STATUS_TEXT));
    const std::wstring length = Header(request, WINHTTP_QUERY_CONTENT_LENGTH);
    if (!length.empty() && _wcstoui64(length.c_str(), nullptr, 10) > maximum) {
      throw AppError(L"The online response exceeds the download size limit.");
    }
    std::string body;
    char buffer[16384];
    for (;;) {
      DWORD count = 0;
      const BOOL read = WinHttpReadData(request, buffer, sizeof(buffer), &count);
      const DWORD readError = read ? 0 : GetLastError();
      if (watchdog.Fired()) ThrowStopped(cancel);
      if (!read) throw AppError(HttpMessage(readError));
      if (count == 0) break;
      if (body.size() + count > maximum) throw AppError(L"The online response exceeds the download size limit.");
      body.append(buffer, count);
    }
    return body;
  }
}

std::wstring Text(const json::Value& item, std::wstring_view name)
{
  const json::Value* value = item.Find(name);
  return value && value->type == json::Value::Type::String ? value->string : L"";
}

std::mutex musicBrainzGate;
std::chrono::steady_clock::time_point nextMusicBrainzRequest;

} // namespace

// ===================== Queries and candidates =======================

SongQuery SongQuery::FromTrack(const Track& track)
{
  std::wstring title = TrimText(track.title);
  std::wstring artist = TrimText(track.artist);
  if (title.empty()) {
    static const std::wregex number(LR"(^\s*(?:\d{1,3}\s*[._-]\s*|0\d{1,2}\s+))");
    title = std::regex_replace(FileNameWithoutExtension(track.filePath), number, L"", std::regex_constants::format_first_only);
    const size_t dash = title.find(L" - ");
    if (artist.empty() && dash != std::wstring::npos) {
      artist = TrimText(std::wstring_view(title).substr(0, dash));
      title = TrimText(std::wstring_view(title).substr(dash + 3));
    }
  }
  return { title, artist, TrimText(track.album), track.durationSeconds };
}

std::wstring SongCandidate::Description() const
{
  return title + L"  /  " + artist + L"  /  " + album + L"  /  " + TimeDescription(duration) +
    (!syncedLyrics.empty() ? L"  [timed lyrics]" : !plainLyrics.empty() ? L"  [plain lyrics]" : L"  [no lyrics]");
}

std::wstring SongMatch::Description() const
{
  // .NET's P0 rounds half away from zero.
  const long long percent = std::llround(score * 100);
  return std::to_wstring(percent) + L"% match score  |  " + song.Description();
}

// ===================== Matching =======================

namespace SongMatching {

std::wstring Normalize(std::wstring_view value)
{
  std::wstring result;
  ForEachCodePoint(Nfkc(value), [&](UChar32 c) {
    if (IsLetterOrDigit(c)) AppendCodePoint(result, u_tolower(c));
  });
  return result;
}

std::wstring Artists(std::wstring_view value)
{
  static const std::wstring separators = L"\x3001&;/,\xFF0C\xFF1B|";
  std::vector<std::wstring> names;
  std::wstring current;
  const auto flush = [&] {
    std::wstring name = Normalize(current);
    if (!name.empty()) names.push_back(std::move(name));
    current.clear();
  };
  for (const wchar_t c : value) {
    if (separators.find(c) != std::wstring::npos) flush();
    else current += c;
  }
  flush();
  std::sort(names.begin(), names.end());
  std::wstring joined;
  for (const std::wstring& name : names) joined += (joined.empty() ? L"" : L"|") + name;
  return joined;
}

double Similarity(std::wstring_view leftText, std::wstring_view rightText)
{
  const std::wstring left = Normalize(leftText), right = Normalize(rightText);
  if (left == right) return 1;
  if (left.empty() || right.empty()) return 0;
  std::vector<int> row(right.size() + 1);
  for (size_t j = 0; j < row.size(); j++) row[j] = static_cast<int>(j);
  for (size_t i = 1; i <= left.size(); i++) {
    int previous = row[0];
    row[0] = static_cast<int>(i);
    for (size_t j = 1; j <= right.size(); j++) {
      const int old = row[j];
      row[j] = std::min(std::min(row[j] + 1, row[j - 1] + 1), previous + (left[i - 1] == right[j - 1] ? 0 : 1));
      previous = old;
    }
  }
  return 1 - row.back() / static_cast<double>(std::max(left.size(), right.size()));
}

std::vector<SongMatch> Rank(const SongQuery& query, const std::vector<SongCandidate>& candidates)
{
  std::vector<SongMatch> matches;
  for (const SongCandidate& song : candidates) {
    double weight = 0.65, score = 0.65 * Similarity(query.title, song.title);
    if (!query.artist.empty()) {
      weight += 0.2;
      score += 0.2 * Similarity(Artists(query.artist), Artists(song.artist));
    }
    if (!query.album.empty()) {
      weight += 0.05;
      score += 0.05 * Similarity(query.album, song.album);
    }
    if (query.duration > 0 && song.duration > 0) {
      weight += 0.1;
      score += 0.1 * std::max(0.0, 1 - std::abs(query.duration - song.duration) / 10);
    }
    matches.push_back({ song, score / weight });
  }
  std::stable_sort(matches.begin(), matches.end(), [](const SongMatch& a, const SongMatch& b) {
    if (a.score != b.score) return a.score > b.score;
    return !a.song.syncedLyrics.empty() && b.song.syncedLyrics.empty();
  });
  return matches;
}

std::optional<SongCandidate> Automatic(const SongQuery& query, const std::vector<SongMatch>& matches)
{
  if (query.artist.empty() || query.duration <= 0 || Normalize(query.title).size() < 2) return std::nullopt;
  const std::wstring title = Normalize(query.title), artists = Artists(query.artist), album = Normalize(query.album);
  std::vector<const SongMatch*> plausible;
  std::set<std::wstring> albums;
  for (const SongMatch& match : matches) {
    const SongCandidate& song = match.song;
    const bool same = Normalize(song.title) == title && Artists(song.artist) == artists && song.duration > 0 &&
      std::abs(query.duration - song.duration) <= 3 && (query.album.empty() || album == Normalize(song.album));
    if (!same) continue;
    plausible.push_back(&match);
    albums.insert(Normalize(song.album));
  }
  if (albums.size() != 1) return std::nullopt;
  std::stable_sort(plausible.begin(), plausible.end(), [&](const SongMatch* a, const SongMatch* b) {
    const double da = std::abs(query.duration - a->song.duration), db = std::abs(query.duration - b->song.duration);
    if (da != db) return da < db;
    return !a->song.syncedLyrics.empty() && b->song.syncedLyrics.empty();
  });
  return plausible.front()->song;
}

} // namespace SongMatching

// ===================== Protocol =======================

namespace OnlineSongs {

std::wstring EscapeData(std::wstring_view text)
{
  static const char hex[] = "0123456789ABCDEF";
  std::wstring escaped;
  for (const unsigned char c : Narrow(text)) {
    const bool unreserved = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '.' ||
      c == '_' || c == '~';
    if (unreserved) {
      escaped += static_cast<wchar_t>(c);
      continue;
    }
    escaped += L'%';
    escaped += static_cast<wchar_t>(hex[c >> 4]);
    escaped += static_cast<wchar_t>(hex[c & 15]);
  }
  return escaped;
}

std::wstring SearchUrl(const SongQuery& query)
{
  std::wstring url = L"https://lrclib.net/api/search?track_name=" + EscapeData(query.title);
  if (!query.artist.empty()) url += L"&artist_name=" + EscapeData(query.artist);
  if (!query.album.empty()) url += L"&album_name=" + EscapeData(query.album);
  return url;
}

std::vector<SongCandidate> ParseSearch(const std::string& utf8)
{
  const json::Value root = json::Parse(utf8);
  if (root.type != json::Value::Type::Array) throw AppError(L"LRCLIB returned an invalid search response.", AppError::Kind::InvalidData);
  std::vector<SongCandidate> songs;
  std::set<long long> seen;
  const size_t limit = std::min<size_t>(root.items.size(), 50);
  for (size_t i = 0; i < limit; i++) {
    const json::Value& item = root.items[i];
    if (item.type != json::Value::Type::Object) throw AppError(L"LRCLIB returned an invalid candidate.", AppError::Kind::InvalidData);
    SongCandidate song;
    song.title = Text(item, L"trackName");
    song.artist = Text(item, L"artistName");
    song.album = Text(item, L"albumName");
    song.syncedLyrics = Text(item, L"syncedLyrics");
    song.plainLyrics = Text(item, L"plainLyrics");
    const json::Value* id = item.Find(L"id");
    const bool integer = id && id->type == json::Value::Type::Number && !id->numberText.empty() &&
      id->numberText.find_first_of(".eE") == std::string::npos && std::abs(id->number) < 9.2e18;
    if (song.title.empty() || song.title.size() > 256 || song.artist.size() > 256 || song.album.size() > 256 ||
      Narrow(song.syncedLyrics).size() > 2 * 1024 * 1024 || Narrow(song.plainLyrics).size() > 2 * 1024 * 1024 || !integer) {
      continue;
    }
    song.id = _atoi64(id->numberText.c_str());
    if (song.id <= 0) continue;
    const json::Value* time = item.Find(L"duration");
    song.duration = time && time->type == json::Value::Type::Number && std::isfinite(time->number) && time->number >= 0 ? time->number : 0;
    const json::Value* flag = item.Find(L"instrumental");
    song.instrumental = flag && flag->type == json::Value::Type::Bool && flag->boolean;
    // DistinctBy(Id) keeps the first occurrence.
    const bool fresh = seen.insert(song.id).second;
    if (fresh) songs.push_back(std::move(song));
  }
  if (!root.items.empty() && songs.empty()) throw AppError(L"LRCLIB returned no valid candidates.", AppError::Kind::InvalidData);
  return songs;
}

std::vector<std::wstring> MatchingReleases(const std::string& utf8, const SongCandidate& song)
{
  const json::Value root = json::Parse(utf8);
  const json::Value* releases = root.type == json::Value::Type::Object ? root.Find(L"releases") : nullptr;
  if (!releases || releases->type != json::Value::Type::Array) {
    throw AppError(L"MusicBrainz returned an invalid release response.", AppError::Kind::InvalidData);
  }
  std::vector<std::wstring> ids;
  for (const json::Value& release : releases->items) {
    if (release.type != json::Value::Type::Object) continue;
    const std::optional<GUID> id = ParseGuid(Text(release, L"id"));
    const json::Value* credits = release.Find(L"artist-credit");
    if (SongMatching::Normalize(Text(release, L"title")) != SongMatching::Normalize(song.album) || !id || !credits ||
      credits->type != json::Value::Type::Array) {
      continue;
    }
    std::wstring artist;
    for (size_t i = 0; i < credits->items.size(); i++) {
      if (i > 0) artist += L"; ";
      if (credits->items[i].type == json::Value::Type::Object) artist += Text(credits->items[i], L"name");
    }
    if (SongMatching::Normalize(artist) != SongMatching::Normalize(song.artist)) continue;
    ids.push_back(GuidText(*id));
  }
  return ids;
}

bool Allowed(std::wstring_view text, bool artwork)
{
  const std::optional<Url> url = Crack(text);
  if (!url || !url->https || url->port != INTERNET_DEFAULT_HTTPS_PORT || url->userInfo) return false;
  const std::wstring& host = url->host;
  if (host == L"lrclib.net" || host == L"www.lrclib.net" || host == L"musicbrainz.org") return true;
  return artwork && (host == L"coverartarchive.org" || host == L"archive.org" || EndsWithIgnoreCase(host, L".archive.org"));
}

} // namespace OnlineSongs

// ===================== Lookup =======================

std::vector<SongMatch> OnlineSongLookup::Search(const SongQuery& query, const CancelToken& cancel)
{
  if (Trim(query.title).empty() || query.title.size() > 256 || query.artist.size() > 256 || query.album.size() > 256) {
    throw AppError(L"Enter a song title; search fields must be at most 256 characters.");
  }
  const std::optional<std::string> body = Read(OnlineSongs::SearchUrl(query), 6 * 1024 * 1024, false, cancel);
  return SongMatching::Rank(query, OnlineSongs::ParseSearch(body.value_or("")));
}

/*****************************************************************************
 * OnlineSongLookup::GetCover
 *
 * MusicBrainz asks clients for at most one request per second; the gate
 * serializes every lookup in the process and spaces them 1.1 s apart.
 *
 *****************************************************************************/
std::optional<std::string> OnlineSongLookup::GetCover(const SongCandidate& song, const CancelToken& cancel)
{
  if (song.artist.empty() || song.album.empty()) return std::nullopt;
  const auto quote = [](const std::wstring& value) {
    std::wstring quoted = L"\"";
    for (const wchar_t c : value) {
      if (c == L'\\' || c == L'"') quoted += L'\\';
      quoted += c;
    }
    return quoted + L"\"";
  };
  const std::wstring query = L"release:" + quote(song.album) + L" AND artist:" + quote(song.artist);
  std::optional<std::string> body;
  {
    std::unique_lock<std::mutex> lock(musicBrainzGate, std::defer_lock);
    while (!lock.try_lock()) {
      ThrowIfCancelled(cancel);
      Sleep(25);
    }
    struct Spacing {
      ~Spacing() { nextMusicBrainzRequest = std::chrono::steady_clock::now() + std::chrono::milliseconds(1100); }
    } spacing;
    const auto delay = std::chrono::duration_cast<std::chrono::milliseconds>(nextMusicBrainzRequest - std::chrono::steady_clock::now());
    if (delay.count() > 0) Wait(delay, cancel, std::chrono::steady_clock::now() + delay + std::chrono::seconds(1));
    body = Read(L"https://musicbrainz.org/ws/2/release/?fmt=json&limit=5&query=" + OnlineSongs::EscapeData(query), 1024 * 1024, false, cancel);
  }
  for (const std::wstring& id : OnlineSongs::MatchingReleases(body.value_or(""), song)) {
    std::optional<std::string> image = Read(L"https://coverartarchive.org/release/" + id + L"/front-250", 8 * 1024 * 1024, true, cancel);
    if (image) {
      AudioFileEditor::ValidateArtwork(*image);
      return image;
    }
  }
  return std::nullopt;
}

} // namespace wplayer
