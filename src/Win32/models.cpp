/************************************************************************
 *
 *  WPlayer - Library Model
 *
 *  FILE:      models.cpp
 *
 *  PURPOSE:   Ports of Models.cs, WindowLayout.cs and LibraryStore.cs.
 *             The JSON is written the way System.Text.Json wrote it for
 *             1.x (PascalCase, property order, enums as numbers, GUIDs in
 *             "D" form, CRLF indentation, non-ASCII escaped) so either
 *             version can read and rewrite the other's library.
 *
 *  Update:    2026.11 Native Win32 port (2.0.0)
 *
 ************************************************************************/

#include "models.h"

#include <knownfolders.h>
#include <shlobj.h>

#include <algorithm>
#include <charconv>
#include <cmath>
#include <limits>
#include <mutex>
#include <unordered_set>

namespace wplayer {

// ===================== Tracks and playlists =======================

std::wstring Track::Format() const
{
  std::wstring extension = Extension(filePath);
  if (!extension.empty() && extension[0] == L'.') extension.erase(0, 1);
  return ToUpperInvariant(extension);
}

bool Track::IsRaw() const
{
  return AudioFiles::IsRaw(filePath);
}

std::wstring Track::DurationText() const
{
  return durationSeconds > 0 ? TimeText(durationSeconds) : L"--:--";
}

void Playlist::Renumber()
{
  for (size_t i = 0; i < tracks.size(); ++i) tracks[i]->sequence = static_cast<int>(i + 1);
}

std::wstring Playlist::Summary() const
{
  return std::to_wstring(tracks.size()) + (tracks.size() == 1 ? L" file" : L" files");
}

TrackPtr Playlist::Find(const GUID& track) const
{
  const int index = IndexOf(track);
  return index < 0 ? nullptr : tracks[static_cast<size_t>(index)];
}

int Playlist::IndexOf(const GUID& track) const
{
  for (size_t i = 0; i < tracks.size(); ++i) {
    if (tracks[i]->id == track) return static_cast<int>(i);
  }
  return -1;
}

// ===================== Settings =======================

void WindowLayout::Validate() const
{
  const bool valid = width >= 1 && width <= 100000 && height >= 1 && height <= 100000 &&
    static_cast<long long>(left) + width <= std::numeric_limits<int>::max() &&
    static_cast<long long>(top) + height <= std::numeric_limits<int>::max() &&
    std::isfinite(playlistWidth) && playlistWidth >= 170 && playlistWidth <= 440 &&
    std::isfinite(filePanelFraction) && filePanelFraction > 0 && filePanelFraction < 1;
  if (!valid) throw AppError(L"Invalid saved window layout. Check settings.json in the WPlayer library.", AppError::Kind::InvalidData);
}

const PlaylistMemory* PlayerSettings::Recall(const GUID& playlist) const
{
  for (const auto& memory : playlistMemory) {
    if (memory.playlist == playlist) return &memory;
  }
  return nullptr;
}

// Most recently used first; the oldest entries beyond MaxPlaylistMemory are dropped.
void PlayerSettings::Remember(const GUID& playlist, const GUID& track, double position)
{
  Forget(playlist);
  playlistMemory.insert(playlistMemory.begin(), { playlist, track, std::isfinite(position) ? std::max(0.0, position) : 0.0 });
  if (playlistMemory.size() > MaxPlaylistMemory) playlistMemory.resize(MaxPlaylistMemory);
}

void PlayerSettings::Forget(const GUID& playlist)
{
  std::erase_if(playlistMemory, [&](const PlaylistMemory& memory) { return memory.playlist == playlist; });
}

void PlayerSettings::Validate()
{
  std::unordered_set<GUID, GuidHash> order;
  bool orderValid = true;
  for (const GUID& id : playlistOrder) {
    const bool added = order.insert(id).second;
    if (IsEmptyGuid(id) || !added) orderValid = false;
  }
  std::unordered_set<GUID, GuidHash> remembered;
  bool memoryValid = true;
  for (const auto& memory : playlistMemory) {
    const bool added = remembered.insert(memory.playlist).second;
    if (IsEmptyGuid(memory.playlist) || IsEmptyGuid(memory.track) || !std::isfinite(memory.position) || !added) memoryValid = false;
  }
  const int modeValue = static_cast<int>(mode);
  const int themeValue = static_cast<int>(theme);
  const int accentValue = static_cast<int>(accent);
  const bool valid = rawSampleRate >= 8000 && rawSampleRate <= 192000 && rawChannels >= 1 && rawChannels <= 2 &&
    (rawBitsPerSample == 8 || rawBitsPerSample == 16 || rawBitsPerSample == 24 || rawBitsPerSample == 32) &&
    std::isfinite(volume) && volume >= 0 && volume <= 1 && modeValue >= 0 && modeValue <= 5 &&
    themeValue >= 0 && themeValue <= 2 && accentValue >= 0 && accentValue <= 4 && orderValid && memoryValid;
  if (!valid) throw AppError(L"Invalid player settings. Check settings.json in the WPlayer library.", AppError::Kind::InvalidData);
  for (auto& memory : playlistMemory) memory.position = std::max(0.0, memory.position);
  if (playlistMemory.size() > MaxPlaylistMemory) playlistMemory.resize(MaxPlaylistMemory);
  if (layout) layout->Validate();
}

// ===================== File types =======================

namespace {

std::mutex supportedGate;

std::vector<std::wstring>& SupportedList()
{
  static std::vector<std::wstring> list = FormatProbe::Baseline();
  return list;
}

} // namespace

bool AudioFiles::IsRaw(std::wstring_view path)
{
  const std::wstring extension = Extension(path);
  return EqualsIgnoreCase(extension, L".raw") || EqualsIgnoreCase(extension, L".pcm");
}

bool AudioFiles::IsSupported(std::wstring_view path)
{
  const std::wstring extension = ToLowerInvariant(Extension(path));
  std::lock_guard lock(supportedGate);
  return std::binary_search(SupportedList().begin(), SupportedList().end(), extension);
}

void AudioFiles::SetSupported(const std::vector<std::wstring>& extensions)
{
  std::vector<std::wstring> merged = FormatProbe::Merge(extensions);
  std::lock_guard lock(supportedGate);
  SupportedList() = std::move(merged);
}

std::vector<std::wstring> AudioFiles::Supported()
{
  std::lock_guard lock(supportedGate);
  return SupportedList();
}

std::wstring AudioFiles::SupportedPatterns()
{
  std::wstring patterns;
  for (const std::wstring& extension : Supported()) patterns += (patterns.empty() ? L"*" : L";*") + extension;
  return patterns;
}

bool AudioFiles::IsKnown(std::wstring_view path)
{
  const std::wstring extension = ToLowerInvariant(Extension(path));
  const auto& baseline = FormatProbe::Baseline();
  const auto& candidates = FormatProbe::Candidates();
  return std::binary_search(baseline.begin(), baseline.end(), extension) ||
    std::binary_search(candidates.begin(), candidates.end(), extension);
}

/*****************************************************************************
 * TimeText
 *
 * TimeSpan.FromSeconds rounds to whole milliseconds; the display then
 * truncates to whole seconds, with total hours (or total minutes below one
 * hour) as the leading field.
 *
 *****************************************************************************/
std::wstring TimeText(double seconds)
{
  const double clamped = std::isfinite(seconds) ? std::max(0.0, seconds) : 0.0;
  const long long total = std::llround(clamped * 1000.0) / 1000;
  wchar_t buffer[48];
  if (total >= 3600) swprintf_s(buffer, L"%lld:%02lld:%02lld", total / 3600, (total / 60) % 60, total % 60);
  else swprintf_s(buffer, L"%lld:%02lld", total / 60, total % 60);
  return buffer;
}

// ===================== JSON reading =======================

namespace {

// Thrown for anything STJ would have reported as a JsonException: syntax
// and type errors. Validation failures stay AppError, as in 1.x.
struct FormatError : AppError {
  explicit FormatError(std::wstring message) : AppError(std::move(message), Kind::InvalidData) {}
};

[[noreturn]] void Mismatch(const std::wstring& path)
{
  throw FormatError(L"The JSON value could not be converted. Path: $." + path + L".");
}

json::Value ParseDocument(const std::string& utf8)
{
  std::string_view text = utf8;
  if (text.size() >= 3 && text.substr(0, 3) == "\xEF\xBB\xBF") text.remove_prefix(3);
  try {
    return json::Parse(text);
  } catch (const AppError& error) {
    throw FormatError(error.Message());
  }
}

double ReadDouble(const json::Value& value, const std::wstring& name)
{
  if (value.type != json::Value::Type::Number) Mismatch(name);
  return value.number;
}

template <typename T>
T ReadInteger(const json::Value& value, const std::wstring& name)
{
  if (value.type != json::Value::Type::Number || value.numberText.find_first_of(".eE") != std::string::npos) Mismatch(name);
  if (value.number < static_cast<double>(std::numeric_limits<T>::min()) || value.number > static_cast<double>(std::numeric_limits<T>::max())) Mismatch(name);
  // from_chars keeps 64-bit values exact where the double would round
  T result{};
  const auto parsed = std::from_chars(value.numberText.data(), value.numberText.data() + value.numberText.size(), result);
  if (parsed.ec != std::errc()) Mismatch(name);
  return result;
}

bool ReadBool(const json::Value& value, const std::wstring& name)
{
  if (value.type != json::Value::Type::Bool) Mismatch(name);
  return value.boolean;
}

// STJ assigns null to reference-type properties; callers decide what that means.
std::optional<std::wstring> ReadString(const json::Value& value, const std::wstring& name)
{
  if (value.type == json::Value::Type::Null) return std::nullopt;
  if (value.type != json::Value::Type::String) Mismatch(name);
  return value.string;
}

GUID ReadGuid(const json::Value& value, const std::wstring& name)
{
  if (value.type != json::Value::Type::String) Mismatch(name);
  const auto id = ParseGuid(value.string);
  if (!id) Mismatch(name);
  return *id;
}

std::optional<GUID> ReadOptionalGuid(const json::Value& value, const std::wstring& name)
{
  if (value.type == json::Value::Type::Null) return std::nullopt;
  return ReadGuid(value, name);
}

[[noreturn]] void InvalidPlaylist()
{
  throw AppError(L"The playlist identity, name, or track list is invalid.", AppError::Kind::InvalidData);
}

[[noreturn]] void InvalidTrack()
{
  throw AppError(L"The playlist contains an invalid track.", AppError::Kind::InvalidData);
}

void WriteOptionalGuid(json::Writer& w, const std::optional<GUID>& id)
{
  if (id) w.String(GuidText(*id));
  else w.Null();
}

// Lenient, unlike the other members: an unreadable probe result only means probing again.
std::optional<FormatCapabilities> ReadFormatCapabilities(const json::Value& value)
{
  if (value.type != json::Value::Type::Object) return std::nullopt;
  const json::Value* version = value.Find(L"ProbeVersion");
  const json::Value* app = value.Find(L"AppVersion");
  const json::Value* audio = value.Find(L"AudioExtensions");
  const bool valid = version && version->type == json::Value::Type::Number && version->numberText.find_first_of(".eE") == std::string::npos &&
    std::abs(version->number) <= std::numeric_limits<int>::max() && app && app->type == json::Value::Type::String &&
    audio && audio->type == json::Value::Type::Array && !audio->items.empty();
  if (!valid) return std::nullopt;
  FormatCapabilities capabilities;
  capabilities.probeVersion = static_cast<int>(version->number);
  capabilities.appVersion = app->string;
  for (const json::Value& item : audio->items) {
    if (item.type != json::Value::Type::String) return std::nullopt;
    capabilities.audioExtensions.push_back(item.string);
  }
  return capabilities;
}

} // namespace

// ===================== Playlist documents =======================

/*****************************************************************************
 * LibraryStore::ParsePlaylist
 *
 * A null track entry or a missing file path fails the whole list, as 1.x's
 * validation of the deserialised object did.
 *
 *****************************************************************************/
Playlist LibraryStore::ParsePlaylist(const std::string& utf8)
{
  const json::Value root = ParseDocument(utf8);
  if (root.type == json::Value::Type::Null) throw AppError(L"The playlist is empty.", AppError::Kind::InvalidData);
  if (root.type != json::Value::Type::Object) Mismatch(L"");
  Playlist playlist;
  playlist.id = GUID{};
  bool hasName = true, hasTracks = true;
  for (const auto& [key, value] : root.members) {
    if (key == L"Id") playlist.id = ReadGuid(value, key);
    else if (key == L"Name") { auto name = ReadString(value, key); hasName = name.has_value(); playlist.name = name.value_or(L""); }
    else if (key == L"Tracks") {
      playlist.tracks.clear();
      if (value.type == json::Value::Type::Null) { hasTracks = false; continue; }
      if (value.type != json::Value::Type::Array) Mismatch(key);
      hasTracks = true;
      for (size_t i = 0; i < value.items.size(); ++i) {
        const auto& item = value.items[i];
        const std::wstring at = L"Tracks[" + std::to_wstring(i) + L"]";
        if (item.type == json::Value::Type::Null) InvalidTrack();
        if (item.type != json::Value::Type::Object) Mismatch(at);
        auto track = std::make_shared<Track>();
        bool hasPath = true;
        for (const auto& [field, member] : item.members) {
          const std::wstring name = at + L"." + field;
          if (field == L"Id") track->id = ReadGuid(member, name);
          else if (field == L"FilePath") { auto text = ReadString(member, name); hasPath = text.has_value(); track->filePath = text.value_or(L""); }
          else if (field == L"Title") track->title = ReadString(member, name).value_or(L"");
          else if (field == L"Artist") track->artist = ReadString(member, name).value_or(L"");
          else if (field == L"Album") track->album = ReadString(member, name).value_or(L"");
          else if (field == L"DurationSeconds") track->durationSeconds = ReadDouble(member, name);
          else if (field == L"SampleRate") track->sampleRate = ReadInteger<int>(member, name);
          else if (field == L"Channels") track->channels = ReadInteger<int>(member, name);
          else if (field == L"BitsPerSample") track->bitsPerSample = ReadInteger<int>(member, name);
          else if (field == L"Size") track->size = ReadInteger<long long>(member, name);
        }
        if (!hasPath) InvalidTrack();
        playlist.tracks.push_back(std::move(track));
      }
    }
  }
  if (IsEmptyGuid(playlist.id) || !hasName || Trim(playlist.name).empty() || !hasTracks) InvalidPlaylist();
  std::unordered_set<GUID, GuidHash> trackIds;
  for (const auto& track : playlist.tracks) {
    const bool added = trackIds.insert(track->id).second;
    const bool valid = !IsEmptyGuid(track->id) && added && IsPathFullyQualified(track->filePath) &&
      AudioFiles::IsKnown(track->filePath) && std::isfinite(track->durationSeconds) && track->durationSeconds >= 0;
    if (!valid) InvalidTrack();
  }
  playlist.Renumber();
  return playlist;
}

std::string LibraryStore::SerializePlaylist(const Playlist& playlist)
{
  json::Writer w;
  w.BeginObject();
  w.Name(L"Id"); w.String(GuidText(playlist.id));
  w.Name(L"Name"); w.String(playlist.name);
  w.Name(L"Tracks");
  w.BeginArray();
  for (const auto& track : playlist.tracks) {
    w.BeginObject();
    w.Name(L"Id"); w.String(GuidText(track->id));
    w.Name(L"FilePath"); w.String(track->filePath);
    w.Name(L"Title"); w.String(track->title);
    w.Name(L"Artist"); w.String(track->artist);
    w.Name(L"Album"); w.String(track->album);
    w.Name(L"DurationSeconds"); w.Number(track->durationSeconds);
    w.Name(L"SampleRate"); w.Integer(track->sampleRate);
    w.Name(L"Channels"); w.Integer(track->channels);
    w.Name(L"BitsPerSample"); w.Integer(track->bitsPerSample);
    w.Name(L"Size"); w.Integer(track->size);
    w.EndObject();
  }
  w.EndArray();
  w.EndObject();
  return w.Text();
}

// ===================== Settings documents =======================

/*****************************************************************************
 * LibraryStore::ParseSettings
 *
 * Reads the document without validating it; LoadSettings validates so that
 * format errors and invalid values keep 1.x's different outcomes.
 *
 *****************************************************************************/
PlayerSettings LibraryStore::ParseSettings(const std::string& utf8)
{
  const json::Value root = ParseDocument(utf8);
  if (root.type == json::Value::Type::Null) throw FormatError(L"Settings are empty.");
  if (root.type != json::Value::Type::Object) Mismatch(L"");
  PlayerSettings s;
  bool orderNull = false, memoryNull = false, memoryHasNull = false;
  int mode = 0, theme = 0, accent = 0;
  for (const auto& [key, value] : root.members) {
    if (key == L"RawSampleRate") s.rawSampleRate = ReadInteger<int>(value, key);
    else if (key == L"RawChannels") s.rawChannels = ReadInteger<int>(value, key);
    else if (key == L"RawBitsPerSample") s.rawBitsPerSample = ReadInteger<int>(value, key);
    else if (key == L"Volume") s.volume = ReadDouble(value, key);
    else if (key == L"Mode") mode = ReadInteger<int>(value, key);
    else if (key == L"SelectedPlaylist") s.selectedPlaylist = ReadOptionalGuid(value, key);
    else if (key == L"LastPlayedPlaylist") s.lastPlayedPlaylist = ReadOptionalGuid(value, key);
    else if (key == L"LastPlayedTrack") s.lastPlayedTrack = ReadOptionalGuid(value, key);
    else if (key == L"PlaylistOrder") {
      s.playlistOrder.clear();
      orderNull = value.type == json::Value::Type::Null;
      if (orderNull) continue;
      if (value.type != json::Value::Type::Array) Mismatch(key);
      for (size_t i = 0; i < value.items.size(); ++i) s.playlistOrder.push_back(ReadGuid(value.items[i], key + L"[" + std::to_wstring(i) + L"]"));
    }
    else if (key == L"WinsapPath") s.winsapPath = ReadString(value, key).value_or(L"");
    else if (key == L"Theme") theme = ReadInteger<int>(value, key);
    else if (key == L"Accent") accent = ReadInteger<int>(value, key);
    else if (key == L"InfoExpanded") s.infoExpanded = ReadBool(value, key);
    else if (key == L"ShowLyrics") s.showLyrics = ReadBool(value, key);
    else if (key == L"Layout") {
      if (value.type == json::Value::Type::Null) { s.layout.reset(); continue; }
      if (value.type != json::Value::Type::Object) Mismatch(key);
      WindowLayout layout;
      for (const auto& [field, member] : value.members) {
        const std::wstring name = key + L"." + field;
        if (field == L"Left") layout.left = ReadInteger<int>(member, name);
        else if (field == L"Top") layout.top = ReadInteger<int>(member, name);
        else if (field == L"Width") layout.width = ReadInteger<int>(member, name);
        else if (field == L"Height") layout.height = ReadInteger<int>(member, name);
        else if (field == L"Maximized") layout.maximized = ReadBool(member, name);
        else if (field == L"PlaylistWidth") layout.playlistWidth = ReadDouble(member, name);
        else if (field == L"FilePanelFraction") layout.filePanelFraction = ReadDouble(member, name);
      }
      s.layout = layout;
    }
    else if (key == L"PlaylistMemory") {
      s.playlistMemory.clear();
      memoryNull = value.type == json::Value::Type::Null;
      if (memoryNull) continue;
      if (value.type != json::Value::Type::Array) Mismatch(key);
      for (size_t i = 0; i < value.items.size(); ++i) {
        const auto& item = value.items[i];
        const std::wstring at = key + L"[" + std::to_wstring(i) + L"]";
        if (item.type == json::Value::Type::Null) { memoryHasNull = true; continue; }
        if (item.type != json::Value::Type::Object) Mismatch(at);
        PlaylistMemory memory;
        for (const auto& [field, member] : item.members) {
          if (field == L"Playlist") memory.playlist = ReadGuid(member, at + L".Playlist");
          else if (field == L"Track") memory.track = ReadGuid(member, at + L".Track");
          else if (field == L"Position") memory.position = ReadDouble(member, at + L".Position");
        }
        s.playlistMemory.push_back(memory);
      }
    }
    else if (key == L"FormatCapabilities") {
      s.formatCapabilities = ReadFormatCapabilities(value);
    }
    else if (key == L"NetEaseLyrics") s.netEaseLyrics = ReadBool(value, key);
    else {
      s.unknown.emplace_back(key, value);
    }
  }
  s.mode = static_cast<PlaybackMode>(mode);
  s.theme = static_cast<AppTheme>(theme);
  s.accent = static_cast<AccentScheme>(accent);
  // A null list or null entry is what 1.x's Validate rejects; an empty GUID
  // reproduces that rejection without a separate flag in the model.
  if (orderNull) s.playlistOrder = { GUID{} };
  if (memoryNull || memoryHasNull) s.playlistMemory.push_back({});
  return s;
}

std::string LibraryStore::SerializeSettings(const PlayerSettings& s)
{
  json::Writer w;
  w.BeginObject();
  w.Name(L"RawSampleRate"); w.Integer(s.rawSampleRate);
  w.Name(L"RawChannels"); w.Integer(s.rawChannels);
  w.Name(L"RawBitsPerSample"); w.Integer(s.rawBitsPerSample);
  w.Name(L"Volume"); w.Number(s.volume);
  w.Name(L"Mode"); w.Integer(static_cast<int>(s.mode));
  w.Name(L"SelectedPlaylist"); WriteOptionalGuid(w, s.selectedPlaylist);
  w.Name(L"LastPlayedPlaylist"); WriteOptionalGuid(w, s.lastPlayedPlaylist);
  w.Name(L"LastPlayedTrack"); WriteOptionalGuid(w, s.lastPlayedTrack);
  w.Name(L"PlaylistOrder");
  w.BeginArray();
  for (const GUID& id : s.playlistOrder) w.String(GuidText(id));
  w.EndArray();
  w.Name(L"WinsapPath"); w.String(s.winsapPath);
  w.Name(L"Theme"); w.Integer(static_cast<int>(s.theme));
  w.Name(L"Accent"); w.Integer(static_cast<int>(s.accent));
  w.Name(L"InfoExpanded"); w.Bool(s.infoExpanded);
  w.Name(L"ShowLyrics"); w.Bool(s.showLyrics);
  w.Name(L"Layout");
  if (!s.layout) {
    w.Null();
  } else {
    w.BeginObject();
    w.Name(L"Left"); w.Integer(s.layout->left);
    w.Name(L"Top"); w.Integer(s.layout->top);
    w.Name(L"Width"); w.Integer(s.layout->width);
    w.Name(L"Height"); w.Integer(s.layout->height);
    w.Name(L"Maximized"); w.Bool(s.layout->maximized);
    w.Name(L"PlaylistWidth"); w.Number(s.layout->playlistWidth);
    w.Name(L"FilePanelFraction"); w.Number(s.layout->filePanelFraction);
    w.EndObject();
  }
  w.Name(L"PlaylistMemory");
  w.BeginArray();
  for (const auto& memory : s.playlistMemory) {
    w.BeginObject();
    w.Name(L"Playlist"); w.String(GuidText(memory.playlist));
    w.Name(L"Track"); w.String(GuidText(memory.track));
    w.Name(L"Position"); w.Number(memory.position);
    w.EndObject();
  }
  w.EndArray();
  // 2.0 only and off by default; written only when enabled, like FormatCapabilities.
  if (s.netEaseLyrics) {
    w.Name(L"NetEaseLyrics");
    w.Bool(true);
  }
  // Written only once probed, so an unprobed file keeps 1.x's exact layout.
  if (s.formatCapabilities) {
    w.Name(L"FormatCapabilities");
    w.BeginObject();
    w.Name(L"ProbeVersion"); w.Integer(s.formatCapabilities->probeVersion);
    w.Name(L"AppVersion"); w.String(s.formatCapabilities->appVersion);
    w.Name(L"AudioExtensions");
    w.BeginArray();
    for (const std::wstring& extension : s.formatCapabilities->audioExtensions) w.String(extension);
    w.EndArray();
    w.EndObject();
  }
  for (const auto& [name, value] : s.unknown) {
    w.Name(name);
    w.Write(value);
  }
  w.EndObject();
  return w.Text();
}

// ===================== Library store =======================

LibraryStore::LibraryStore(const std::wstring& directory) : root(FullPath(directory))
{
  const int created = SHCreateDirectoryExW(nullptr, root.c_str(), nullptr);
  if (created != ERROR_SUCCESS && created != ERROR_ALREADY_EXISTS && created != ERROR_FILE_EXISTS) {
    ThrowFileError(static_cast<DWORD>(created), root);
  }
}

std::wstring LibraryStore::DefaultRoot()
{
  wchar_t buffer[MAX_PATH * 2]{};
  const DWORD length = GetEnvironmentVariableW(L"USERPROFILE", buffer, static_cast<DWORD>(std::size(buffer)));
  std::wstring profile;
  if (length > 0 && length < std::size(buffer)) profile = buffer;
  if (profile.empty()) {
    PWSTR known = nullptr;
    const HRESULT hr = SHGetKnownFolderPath(FOLDERID_Profile, 0, nullptr, &known);
    if (SUCCEEDED(hr)) profile = known;
    CoTaskMemFree(known);
  }
  if (profile.empty()) throw AppError(L"The user profile folder could not be found.");
  return CombinePath(profile, L".wplayer");
}

std::wstring LibraryStore::PlaylistPath(const GUID& id) const
{
  return CombinePath(root, GuidCompact(id) + L".playlist.json");
}

/*****************************************************************************
 * LibraryStore::LoadPlaylists
 *
 * Each unreadable or invalid file becomes a warning and stays on disk.
 * Files are visited in ordinal-ignore-case order so a duplicated identity is
 * resolved the same way as in 1.x; the result follows the saved custom order,
 * then names in the user's culture.
 *
 *****************************************************************************/
std::vector<PlaylistPtr> LibraryStore::LoadPlaylists(const std::vector<GUID>* order)
{
  std::vector<std::wstring> files;
  WIN32_FIND_DATAW data{};
  const std::wstring pattern = CombinePath(root, L"*.playlist.json");
  HANDLE find = FindFirstFileExW(pattern.c_str(), FindExInfoBasic, &data, FindExSearchNameMatch, nullptr, 0);
  if (find != INVALID_HANDLE_VALUE) {
    UniqueHandle guard(find);
    do {
      const bool directory = (data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
      // FindFirstFile also matches 8.3 aliases, so check the long name
      if (!directory && EndsWithIgnoreCase(data.cFileName, L".playlist.json")) files.push_back(data.cFileName);
    } while (FindNextFileW(find, &data));
    FindClose(guard.release());
  }
  std::sort(files.begin(), files.end(), [](const std::wstring& a, const std::wstring& b) {
    return CompareStringOrdinal(a.c_str(), static_cast<int>(a.size()), b.c_str(), static_cast<int>(b.size()), TRUE) == CSTR_LESS_THAN;
  });
  std::vector<PlaylistPtr> playlists;
  std::unordered_set<GUID, GuidHash> ids;
  for (const auto& name : files) {
    try {
      auto playlist = std::make_shared<Playlist>(ParsePlaylist(ReadFileBytes(CombinePath(root, name))));
      const bool unique = ids.insert(playlist->id).second;
      if (!EqualsIgnoreCase(name, GuidCompact(playlist->id) + L".playlist.json") || !unique) InvalidPlaylist();
      playlists.push_back(std::move(playlist));
    } catch (const AppError& error) {
      warnings.push_back(name + L": " + error.Message());
    }
  }
  auto rank = [&](const Playlist& playlist) {
    if (!order) return std::numeric_limits<size_t>::max();
    const auto found = std::find(order->begin(), order->end(), playlist.id);
    return found == order->end() ? std::numeric_limits<size_t>::max() : static_cast<size_t>(found - order->begin());
  };
  std::stable_sort(playlists.begin(), playlists.end(), [&](const PlaylistPtr& a, const PlaylistPtr& b) {
    const size_t ra = rank(*a), rb = rank(*b);
    if (ra != rb) return ra < rb;
    const int compared = CompareStringEx(LOCALE_NAME_USER_DEFAULT, NORM_IGNORECASE, a->name.c_str(), static_cast<int>(a->name.size()),
      b->name.c_str(), static_cast<int>(b->name.size()), nullptr, nullptr, 0);
    return compared == CSTR_LESS_THAN;
  });
  return playlists;
}

/*****************************************************************************
 * LibraryStore::LoadSettings
 *
 * A document that cannot be read as settings is kept as a backup and the
 * defaults are used. Readable but invalid values are a startup error, as in
 * 1.x, so the user can repair the file instead of silently losing it.
 *
 *****************************************************************************/
PlayerSettings LibraryStore::LoadSettings()
{
  const std::wstring path = CombinePath(root, L"settings.json");
  if (!FileExists(path)) return {};
  PlayerSettings settings;
  try {
    settings = ParseSettings(ReadFileBytes(path));
  } catch (const FormatError& error) {
    const std::wstring backup = path + L".invalid-" + GuidCompact(NewGuid()) + L".bak";
    const BOOL copied = CopyFileW(path.c_str(), backup.c_str(), TRUE);
    if (!copied) ThrowFileError(GetLastError(), backup);
    warnings.push_back(L"settings.json: " + error.Message() + L"\nDefault settings are in use. The original is preserved at " + backup + L".");
    return {};
  }
  settings.Validate();
  return settings;
}

void LibraryStore::Save(const Playlist& playlist)
{
  WriteFileAtomic(PlaylistPath(playlist.id), SerializePlaylist(playlist));
}

void LibraryStore::SaveSettings(PlayerSettings& settings)
{
  settings.Validate();
  WriteFileAtomic(CombinePath(root, L"settings.json"), SerializeSettings(settings));
}

void LibraryStore::Delete(const Playlist& playlist)
{
  const std::wstring path = PlaylistPath(playlist.id);
  const BOOL deleted = DeleteFileW(path.c_str());
  if (!deleted) {
    const DWORD error = GetLastError();
    if (error != ERROR_FILE_NOT_FOUND) ThrowFileError(error, path);
  }
}

} // namespace wplayer
