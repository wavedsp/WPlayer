/************************************************************************
 *
 *  WPlayer - Native Unit Tests
 *
 *  FILE:      tests.cpp
 *
 *  PURPOSE:   The platform-free behaviour of WPlayer, ported from the 1.x
 *             tests\WPlayer.Tests suite: the library store and the 1.x
 *             JSON layout (byte-exact round trips of real-format files),
 *             playback order, RAW and WAV metadata, LRC parsing and
 *             decoding, track import, the tag-edit transaction with
 *             payload preservation and rollback, and the online matching
 *             rules. Fixtures are synthetic WAV and RAW files written into
 *             a fresh folder under artifacts\ whose name contains non-ASCII
 *             characters, so Unicode paths are exercised everywhere. The
 *             engine's own tests run separately (engine_tests).
 *
 *  Update:    2026.11 Native Win32 port (2.0.0)
 *
 ************************************************************************/

#include "editor.h"
#include "importer.h"
#include "lyrics.h"
#include "models.h"
#include "online.h"
#include "playbackorder.h"
#include "reordering.h"
#include "tags.h"
#include "util.h"
#include "winsap.h"

#include <windows.h>
#include <objbase.h>
#include <shlobj.h>
#include <wincodec.h>
#include <wrl/client.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <functional>
#include <set>
#include <thread>

using namespace wplayer;

namespace {

int assertions = 0;
int failures = 0;
std::wstring root;

// ===================== Harness =======================

void Print(const std::wstring& text)
{
  std::printf("%s\n", Narrow(text).c_str());
  std::fflush(stdout);
}

void Check(bool condition, const std::wstring& message)
{
  ++assertions;
  if (condition) return;
  ++failures;
  Print(L"FAIL " + std::to_wstring(assertions) + L": " + message);
}

void Near(double actual, double expected, double tolerance, const std::wstring& message)
{
  Check(std::abs(actual - expected) <= tolerance, message + L" (" + FormatDouble(actual) + L")");
}

bool Throws(const std::function<void()>& action, AppError::Kind kind = AppError::Kind::InvalidData)
{
  try {
    action();
  } catch (const AppError& error) {
    return error.Category() == kind;
  }
  return false;
}

std::wstring Path(const std::wstring& name)
{
  return CombinePath(root, name);
}

void WriteBytes(const std::wstring& path, std::string_view bytes)
{
  WriteFileAtomic(path, bytes);
}

int CountFiles(const std::wstring& directory, const std::wstring& pattern)
{
  WIN32_FIND_DATAW data;
  HANDLE find = FindFirstFileW(CombinePath(directory, pattern).c_str(), &data);
  if (find == INVALID_HANDLE_VALUE) return 0;
  int count = 0;
  do {
    ++count;
  } while (FindNextFileW(find, &data));
  FindClose(find);
  return count;
}

void Put32(std::string& bytes, uint32_t value)
{
  for (int i = 0; i < 4; ++i) bytes.push_back(static_cast<char>((value >> (8 * i)) & 0xFF));
}

void Put16(std::string& bytes, uint16_t value)
{
  bytes.push_back(static_cast<char>(value & 0xFF));
  bytes.push_back(static_cast<char>(value >> 8));
}

// A canonical PCM WAV holding a deterministic, non-silent pattern.
std::string Wave(int rate, int channels, int bits, double seconds)
{
  const uint32_t align = static_cast<uint32_t>(channels * bits / 8);
  const uint32_t frames = static_cast<uint32_t>(rate * seconds);
  std::string data;
  data.reserve(static_cast<size_t>(frames) * align);
  for (uint32_t i = 0; i < frames * align; ++i) data.push_back(static_cast<char>((i * 37 + i / 7) & 0xFF));
  std::string bytes = "RIFF";
  Put32(bytes, 36 + static_cast<uint32_t>(data.size()));
  bytes += "WAVEfmt ";
  Put32(bytes, 16);
  Put16(bytes, 1);
  Put16(bytes, static_cast<uint16_t>(channels));
  Put32(bytes, static_cast<uint32_t>(rate));
  Put32(bytes, static_cast<uint32_t>(rate) * align);
  Put16(bytes, static_cast<uint16_t>(align));
  Put16(bytes, static_cast<uint16_t>(bits));
  bytes += "data";
  Put32(bytes, static_cast<uint32_t>(data.size()));
  return bytes + data;
}

// ===================== Library store =======================

/*****************************************************************************
 * TestStorage
 *
 * The 1.x TestStorage cases, plus byte-exact round trips of files in the
 * layout 1.x writes, so either version can rewrite the other's files
 * without churn.
 *
 *****************************************************************************/
void TestStorage()
{
  const std::wstring library = Path(L"library");
  LibraryStore store(library);
  Check(DirectoryExists(library), L"Creates library directory on first use");
  Check(store.LoadPlaylists().empty(), L"Empty initial library");
  PlayerSettings initial = store.LoadSettings();
  Check(initial.infoExpanded && initial.showLyrics, L"Information and lyrics default to shown for a new library");

  PlayerSettings settings;
  settings.rawChannels = 2;
  settings.rawSampleRate = 44100;
  settings.volume = 0.32;
  settings.mode = PlaybackMode::Shuffle;
  store.SaveSettings(settings);
  PlayerSettings restored = store.LoadSettings();
  Check(restored.rawChannels == 2 && restored.rawSampleRate == 44100 && restored.volume == 0.32 && restored.mode == PlaybackMode::Shuffle,
    L"Settings round trip");

  const std::wstring stereo = Path(L"stereo.wav");
  Playlist playlist;
  playlist.name = L"Listening A/B \u6d4b\u8bd5";
  auto track = std::make_shared<Track>();
  track->filePath = stereo;
  playlist.tracks.push_back(track);
  store.Save(playlist);
  auto loaded = store.LoadPlaylists();
  Check(loaded.size() == 1 && loaded[0]->id == playlist.id && loaded[0]->name == playlist.name && loaded[0]->tracks.size() == 1 &&
          loaded[0]->tracks[0]->filePath == stereo,
    L"Playlist round trip");
  Check(!loaded.empty() && loaded[0]->tracks[0]->sequence == 1, L"Sequence numbers restored");
  playlist.name = L"Renamed";
  store.Save(playlist);
  loaded = store.LoadPlaylists();
  Check(loaded.size() == 1 && loaded[0]->name == L"Renamed", L"Rename persisted without creating another file");
  Check(CountFiles(library, L"*.tmp") == 0, L"No temporary persistence files remain");

  const std::wstring invalid = CombinePath(library, GuidCompact(NewGuid()) + L".playlist.json");
  WriteBytes(invalid, "{ invalid");
  store.Warnings().clear();
  Check(store.LoadPlaylists().size() == 1 && store.Warnings().size() == 1, L"Malformed playlist warned and valid list retained");
  Check(FileExists(invalid), L"Malformed playlist is never deleted");
  const std::wstring wrongTrack = CombinePath(library, GuidCompact(NewGuid()) + L".playlist.json");
  WriteBytes(wrongTrack, "{\"Id\":\"" + Narrow(GuidText(NewGuid())) + "\",\"Name\":\"x\",\"Tracks\":[{\"FilePath\":\"relative.wav\"}]}");
  store.Warnings().clear();
  Check(store.LoadPlaylists().size() == 1 && store.Warnings().size() == 2 && FileExists(wrongTrack),
    L"A playlist with an invalid track is reported and left on disk");
  DeleteFileW(invalid.c_str());
  DeleteFileW(wrongTrack.c_str());
  WriteBytes(stereo, Wave(44100, 2, 16, 0.1));
  store.Delete(playlist);
  Check(store.LoadPlaylists().empty() && FileExists(stereo), L"Deleting playlist preserves audio");

  settings.rawChannels = 3;
  Check(Throws([&] { store.SaveSettings(settings); }), L"Invalid raw format rejected");
  Check(store.LoadSettings().rawChannels == 2, L"Failed save preserves prior settings");
  settings.rawChannels = 2;
  settings.theme = AppTheme::Dark;
  settings.accent = AccentScheme::Purple;
  settings.mode = PlaybackMode::SingleFile;
  store.SaveSettings(settings);
  restored = store.LoadSettings();
  Check(restored.theme == AppTheme::Dark && restored.accent == AccentScheme::Purple && restored.mode == PlaybackMode::SingleFile,
    L"Appearance and single-file mode persist");
  WriteBytes(CombinePath(library, L"settings.json"), "{\"Mode\":2,\"Volume\":0.5}");
  restored = store.LoadSettings();
  Check(restored.mode == PlaybackMode::Shuffle && restored.theme == AppTheme::System && restored.accent == AccentScheme::Blue &&
          !restored.layout && restored.infoExpanded && restored.showLyrics,
    L"Old settings default to expanded information and visible lyrics");
  settings.theme = static_cast<AppTheme>(99);
  Check(Throws([&] { store.SaveSettings(settings); }), L"Unknown appearance settings rejected");
  settings.theme = AppTheme::Light;
  settings.layout = WindowLayout{};
  settings.layout->width = 0;
  settings.layout->height = 780;
  Check(Throws([&] { store.SaveSettings(settings); }), L"Invalid saved window geometry rejected");
  settings.layout->width = 1180;
  settings.layout->filePanelFraction = std::nan("");
  Check(Throws([&] { store.SaveSettings(settings); }), L"Invalid saved panel proportions rejected");
  WriteBytes(CombinePath(library, L"settings.json"), "{ broken settings");
  store.Warnings().clear();
  Check(store.LoadSettings().rawSampleRate == 16000 && store.Warnings().size() == 1, L"Malformed settings use defaults");
  Check(CountFiles(library, L"settings.json.invalid-*.bak") == 1, L"Malformed settings preserved in backup");

  PlayerSettings memory;
  const GUID a = NewGuid(), b = NewGuid();
  for (size_t i = 0; i < PlayerSettings::MaxPlaylistMemory + 5; ++i) memory.Remember(NewGuid(), NewGuid());
  memory.Remember(a, b, 12.5);
  Check(memory.playlistMemory.size() == PlayerSettings::MaxPlaylistMemory, L"Playlist memory keeps the 200 most recent entries");
  const PlaylistMemory* recalled = memory.Recall(a);
  Check(recalled && recalled->track == b && recalled->position == 12.5, L"Playlist memory recalls track and position");
  memory.Forget(a);
  Check(!memory.Recall(a), L"Playlist memory forgets a deleted playlist");
  Print(L"Storage passed.");
}

/*****************************************************************************
 * TestFormats
 *
 * Files exactly as 1.x's System.Text.Json writes them: CRLF, two-space
 * indent, upper-case \u escapes for non-ASCII text and shortest
 * round-trip numbers. Unknown settings members survive a rewrite.
 *
 *****************************************************************************/
void TestFormats()
{
  const std::string playlist =
    "{\r\n"
    "  \"Id\": \"f8e7aabe-e628-43d5-b17c-089467e7a3ab\",\r\n"
    "  \"Name\": \"Test \\u6D4B\\u8BD5 \\u0022q\\u0022\",\r\n"
    "  \"Tracks\": [\r\n"
    "    {\r\n"
    "      \"Id\": \"e26c5125-80d4-4f5e-b495-703bff79642c\",\r\n"
    "      \"FilePath\": \"C:\\\\Data\\\\wav\\\\Female2_officeNoise.wav\",\r\n"
    "      \"Title\": \"\",\r\n"
    "      \"Artist\": \"A; B\",\r\n"
    "      \"Album\": \"\",\r\n"
    "      \"DurationSeconds\": 8.000125,\r\n"
    "      \"SampleRate\": 48000,\r\n"
    "      \"Channels\": 1,\r\n"
    "      \"BitsPerSample\": 16,\r\n"
    "      \"Size\": 768056\r\n"
    "    }\r\n"
    "  ]\r\n"
    "}";
  const Playlist parsed = LibraryStore::ParsePlaylist(playlist);
  Check(parsed.name == L"Test \u6d4b\u8bd5 \"q\"" && parsed.tracks.size() == 1 && parsed.tracks[0]->durationSeconds == 8.000125 &&
          parsed.tracks[0]->size == 768056,
    L"Real-format playlist parsed");
  Check(LibraryStore::SerializePlaylist(parsed) == playlist, L"Real-format playlist re-serialised byte for byte");

  const std::string settings =
    "{\r\n"
    "  \"RawSampleRate\": 16000,\r\n"
    "  \"RawChannels\": 1,\r\n"
    "  \"RawBitsPerSample\": 16,\r\n"
    "  \"Volume\": 0.37310167310167386,\r\n"
    "  \"Mode\": 0,\r\n"
    "  \"SelectedPlaylist\": \"c6f8d95c-6c39-4ed0-a166-6c632f1fae78\",\r\n"
    "  \"LastPlayedPlaylist\": \"c6f8d95c-6c39-4ed0-a166-6c632f1fae78\",\r\n"
    "  \"LastPlayedTrack\": \"44e35fd5-bd2e-40e6-94dc-00028a9933ca\",\r\n"
    "  \"PlaylistOrder\": [\r\n"
    "    \"c6f8d95c-6c39-4ed0-a166-6c632f1fae78\",\r\n"
    "    \"93a10918-f382-4394-9b65-c78649192637\"\r\n"
    "  ],\r\n"
    "  \"WinsapPath\": \"\",\r\n"
    "  \"Theme\": 2,\r\n"
    "  \"Accent\": 1,\r\n"
    "  \"InfoExpanded\": true,\r\n"
    "  \"ShowLyrics\": true,\r\n"
    "  \"Layout\": {\r\n"
    "    \"Left\": 580,\r\n"
    "    \"Top\": 300,\r\n"
    "    \"Width\": 2495,\r\n"
    "    \"Height\": 1534,\r\n"
    "    \"Maximized\": false,\r\n"
    "    \"PlaylistWidth\": 227,\r\n"
    "    \"FilePanelFraction\": 0.46278644462301527\r\n"
    "  },\r\n"
    "  \"PlaylistMemory\": [\r\n"
    "    {\r\n"
    "      \"Playlist\": \"c6f8d95c-6c39-4ed0-a166-6c632f1fae78\",\r\n"
    "      \"Track\": \"44e35fd5-bd2e-40e6-94dc-00028a9933ca\",\r\n"
    "      \"Position\": 42.5\r\n"
    "    }\r\n"
    "  ]\r\n"
    "}";
  const PlayerSettings loaded = LibraryStore::ParseSettings(settings);
  Check(loaded.volume == 0.37310167310167386 && loaded.theme == AppTheme::Dark && loaded.accent == AccentScheme::Green && loaded.layout &&
          loaded.layout->playlistWidth == 227 && loaded.playlistOrder.size() == 2 && loaded.playlistMemory.size() == 1 &&
          loaded.playlistMemory[0].position == 42.5,
    L"Real-format settings parsed");
  Check(LibraryStore::SerializeSettings(loaded) == settings, L"Real-format settings re-serialised byte for byte");
  PlayerSettings opted = loaded;
  opted.netEaseLyrics = true;
  const std::string optedText = LibraryStore::SerializeSettings(opted);
  Check(!loaded.netEaseLyrics && optedText.find("\"NetEaseLyrics\": true") != std::string::npos &&
          LibraryStore::ParseSettings(optedText).netEaseLyrics && LibraryStore::ParseSettings(optedText).unknown.empty(),
    L"NetEase lyrics option is off by default and round-trips");

  const std::string future = "{\"Volume\":0.5,\"FutureOption\":{\"Nested\":[1,2.50,\"x\"]},\"Mode\":1}";
  const PlayerSettings extended = LibraryStore::ParseSettings(future);
  const std::string rewritten = LibraryStore::SerializeSettings(extended);
  Check(extended.mode == PlaybackMode::ListLoop && rewritten.find("\"FutureOption\": {") != std::string::npos &&
          rewritten.find("2.50") != std::string::npos,
    L"Unknown settings members are preserved on save");
  Check(LibraryStore::SerializeSettings(LibraryStore::ParseSettings(rewritten)) == rewritten, L"Preserved members are stable across saves");
  Check(Throws([] { LibraryStore::ParseSettings("{\"Mode\":\"Shuffle\"}"); }), L"A wrongly typed settings member is a format error");
  Print(L"File formats passed.");
}

// ===================== Playback order =======================

void TestOrder()
{
  std::vector<GUID> ids;
  for (int i = 0; i < 5; ++i) ids.push_back(NewGuid());
  PlaybackOrder order(42);
  order.Select(ids[0]);
  Check(order.Next(ids, ids[0], PlaybackMode::InOrder) == ids[1], L"Ordered next");
  Check(order.Previous(ids, ids[1], PlaybackMode::InOrder) == ids[0], L"Ordered previous");
  Check(!order.Next(ids, ids[4], PlaybackMode::InOrder, true), L"In-order stops at end");
  Check(order.Next(ids, ids[4], PlaybackMode::ListLoop, true) == ids[0], L"List loops");
  Check(order.Next(ids, ids[2], PlaybackMode::RepeatOne, true) == ids[2], L"Repeat-one repeats on end");
  Check(order.Next(ids, ids[2], PlaybackMode::RepeatOne) == ids[3], L"Manual next exits repeat-one track");
  Check(!order.Next(ids, ids[1], PlaybackMode::SingleFile, true), L"One file only stops before the next track");
  Check(order.Next(ids, ids[1], PlaybackMode::SingleFile) == ids[2], L"One file only permits manual next");
  order.Reset();
  order.Select(ids[0]);
  auto key = [](const GUID& id) { return GuidText(id); };
  std::set<std::wstring> visited{ key(ids[0]) };
  GUID current = ids[0];
  for (size_t i = 1; i < ids.size(); ++i) {
    current = *order.Next(ids, current, PlaybackMode::Shuffle);
    Check(visited.insert(key(current)).second, L"Shuffle does not repeat in one cycle");
  }
  Check(visited.size() == ids.size(), L"Shuffle visits every track");
  for (int cycle = 0; cycle < 3; ++cycle) {
    visited.clear();
    for (size_t i = 0; i < ids.size(); ++i) {
      const GUID next = *order.Next(ids, current, PlaybackMode::Shuffle);
      Check(next != current && visited.insert(key(next)).second, L"A full reshuffled cycle has no repetitions");
      current = next;
    }
    Check(visited.size() == ids.size(), L"Every subsequent shuffle cycle includes every file");
  }
  const GUID last = current;
  const GUID previous = *order.Previous(ids, current, PlaybackMode::Shuffle);
  Check(previous != current, L"Shuffle previous follows actual history");
  Check(order.Next(ids, previous, PlaybackMode::Shuffle) == last, L"Shuffle forward restores history");
  for (int i = 0; i < 30; ++i) {
    const GUID next = *order.Next(ids, current, PlaybackMode::Random);
    Check(next != current, L"Random does not immediately repeat");
    current = next;
  }
  Check(!order.Next({}, std::nullopt, PlaybackMode::ListLoop), L"Empty list safe");
  Check(order.Next({ ids[0] }, ids[0], PlaybackMode::Shuffle) == ids[0], L"Single-track shuffle safe");
  Check(TimeText(3661) == L"1:01:01" && TimeText(61.9) == L"1:01", L"Time display");
  Print(L"Playback ordering passed.");
}

// ===================== RAW and WAV =======================

void TestPcm()
{
  PlayerSettings settings;
  settings.rawSampleRate = 44100;
  settings.rawChannels = 2;
  const std::wstring raw = Path(L"stereo \u97f3.raw");
  WriteBytes(raw, std::string(44100 * 2 * 2 * 2, '\x11'));
  Track track;
  track.filePath = raw;
  PcmWave::ReadMetadata(track, settings);
  Check(track.channels == 2 && track.sampleRate == 44100 && track.bitsPerSample == 16, L"Stereo raw format");
  Near(track.durationSeconds, 2, 0.001, L"Stereo raw duration");
  Check(track.Format() == L"RAW" && track.IsRaw(), L"Raw type");
  for (int bits : { 8, 16, 24, 32 }) {
    for (int channels : { 1, 2 }) {
      settings.rawBitsPerSample = bits;
      settings.rawChannels = channels;
      settings.rawSampleRate = 16000;
      const std::wstring source = Path(L"raw-" + std::to_wstring(bits) + L"-" + std::to_wstring(channels) + L".pcm");
      WriteBytes(source, std::string(static_cast<size_t>(16000 * channels * bits / 8), '\0'));
      Track result;
      result.filePath = source;
      PcmWave::ReadMetadata(result, settings);
      Check(result.channels == channels && result.bitsPerSample == bits, L"Raw " + std::to_wstring(bits) + L"-bit header");
      Near(result.durationSeconds, 1, 0.001, L"Raw duration for selected format");
    }
  }
  const std::wstring odd = Path(L"odd.raw");
  WriteBytes(odd, std::string(3, '\x80'));
  settings.rawBitsPerSample = 16;
  settings.rawChannels = 1;
  Track incomplete;
  incomplete.filePath = odd;
  Check(Throws([&] { PcmWave::ReadMetadata(incomplete, settings); }), L"Incomplete raw frames rejected");

  const std::wstring wave = Path(L"wave.wav");
  WriteBytes(wave, Wave(48000, 2, 24, 1.5));
  Track wav;
  wav.filePath = wave;
  PcmWave::ReadMetadata(wav, settings);
  Check(wav.channels == 2 && wav.sampleRate == 48000 && wav.bitsPerSample == 24, L"WAV header");
  Near(wav.durationSeconds, 1.5, 0.001, L"WAV duration");
  std::string truncated = Wave(8000, 1, 16, 0.5);
  truncated.resize(truncated.size() - 10);
  WriteBytes(wave, truncated);
  Check(Throws([&] { PcmWave::ReadMetadata(wav, settings); }), L"Truncated WAV rejected");
  WriteBytes(wave, "RIFX0000WAVE");
  Check(Throws([&] { PcmWave::ReadMetadata(wav, settings); }), L"Non-RIFF WAV rejected");
  Print(L"PCM metadata passed.");
}

// ===================== Lyrics =======================

std::string Utf16(std::wstring_view text, bool bigEndian)
{
  std::string bytes = bigEndian ? "\xFE\xFF" : "\xFF\xFE";
  for (wchar_t c : text) {
    const char high = static_cast<char>(c >> 8), low = static_cast<char>(c & 0xFF);
    bytes.push_back(bigEndian ? high : low);
    bytes.push_back(bigEndian ? low : high);
  }
  return bytes;
}

void TestLyrics()
{
  const LyricsDocument timed = Lyrics::Parse(L"[ti:Song]\n[offset:+500]\n[00:01.00][00:03.50]Chorus \u6b4c\n[00:02.25] Verse\n\n", L"x.lrc");
  Check(timed.IsTimed() && timed.lines.size() == 3, L"Timed lines expanded and metadata skipped");
  Check(timed.lines.size() == 3 && timed.lines[0].seconds && std::abs(*timed.lines[0].seconds - 0.5) < 1e-9 &&
          timed.lines[0].text == L"Chorus \u6b4c",
    L"Positive offset plays lyrics earlier");
  Check(timed.lines.size() == 3 && timed.lines[1].text == L" Verse", L"Lines are ordered by time and keep their text");
  Check(timed.FindLine(0.2) == -1 && timed.FindLine(1.8) == 1 && timed.FindLine(99) == 2, L"Current line lookup");
  const LyricsDocument plain = Lyrics::Parse(L"First line\r\nSecond line\r\n");
  Check(!plain.IsTimed() && plain.lines.size() == 2 && plain.lines[1].text == L"Second line", L"Plain lyrics");
  Check(Lyrics::Decode("\xEF\xBB\xBF[00:01]\xE4\xBD\xA0") == L"[00:01]\u4f60", L"UTF-8 BOM decoded");
  Check(Lyrics::Decode(Utf16(L"[00:01]\u4f60", false)) == L"[00:01]\u4f60", L"UTF-16 LE decoded");
  Check(Lyrics::Decode(Utf16(L"[00:01]\u4f60", true)) == L"[00:01]\u4f60", L"UTF-16 BE decoded");
  Check(Throws([] { Lyrics::Decode("\xC3\x28"); }), L"Invalid UTF-8 rejected");

  const std::wstring audio = Path(L"\u6b4c\u66f2.wav");
  WriteBytes(audio, Wave(8000, 1, 16, 0.2));
  WriteBytes(Path(L"\u6b4c\u66f2.lrc"), Utf16(L"[00:00.10]Line", false));
  const LyricsDocument loaded = Lyrics::Load(audio, NewCancelToken());
  Check(loaded.IsTimed() && loaded.lines.size() == 1 && loaded.warning.empty(), L"Sidecar lyrics loaded from a Unicode path");
  WriteBytes(Path(L"\u6b4c\u66f2.lrc"), std::string(Lyrics::MaximumBytes + 1, 'a'));
  const LyricsDocument large = Lyrics::Load(audio, NewCancelToken());
  Check(large.lines.empty() && large.warning.find(L"2 MiB") != std::wstring::npos, L"Oversized lyrics become a warning");
  DeleteFileW(Path(L"\u6b4c\u66f2.lrc").c_str());
  Check(Lyrics::Load(audio, NewCancelToken()).lines.empty(), L"No sidecar means no lyrics for WAV");
  Print(L"Lyrics passed.");
}

// ===================== Import =======================

void TestImport()
{
  PlayerSettings settings;
  const std::wstring wave = Path(L"import \u97f3.wav");
  WriteBytes(wave, Wave(22050, 1, 16, 1));
  const std::wstring text = Path(L"notes.txt");
  WriteBytes(text, "x");
  const ImportResult result =
    TrackImporter::Import({ wave, wave, text, Path(L"missing.mp3") }, {}, settings, NewCancelToken());
  Check(result.tracks.size() == 1 && result.tracks[0]->sampleRate == 22050 && result.tracks[0]->Format() == L"WAV",
    L"WAV imported once with its format");
  Check(result.warnings.size() == 2, L"Unsupported and missing files reported");
  const ImportResult again = TrackImporter::Import({ wave }, { ToUpperInvariant(wave) }, settings, NewCancelToken());
  Check(again.tracks.empty() && again.warnings.empty(), L"Files already in the playlist are skipped silently");
  Print(L"Import passed.");
}

// ===================== Format capabilities =======================

/*****************************************************************************
 * TestFormatProbe
 *
 * The detected list gates new files only: a playlist that already holds a
 * type this machine no longer detects still loads.
 *
 *****************************************************************************/
void TestFormatProbe()
{
  const std::vector<std::wstring> baseline = { L".mp3", L".pcm", L".raw", L".wav", L".wma" };
  Check(FormatProbe::Normalize({ L"FLAC", L".Mp3", L" .wav ", L"", L"*.ogg", L".flac", L"." }) ==
          std::vector<std::wstring>({ L".flac", L".mp3", L".wav" }),
    L"Extensions are lower-cased, dotted, deduplicated and sorted; malformed ones dropped");
  Check(FormatProbe::Merge({}) == baseline, L"An empty probe result still holds the baseline");
  Check(FormatProbe::Merge({ L".FLAC", L".exe", L"m4a", L".flac" }) ==
          std::vector<std::wstring>({ L".flac", L".m4a", L".mp3", L".pcm", L".raw", L".wav", L".wma" }),
    L"Detected candidates join the baseline; other extensions are refused");

  const std::wstring app = L"2.0.0";
  std::optional<FormatCapabilities> saved;
  Check(FormatProbe::NeedsProbe(saved, app), L"Missing capabilities are probed");
  saved = FormatCapabilities{ FormatProbe::Version, app, { L".flac" } };
  Check(!FormatProbe::NeedsProbe(saved, app), L"Current capabilities are reused");
  saved->probeVersion = FormatProbe::Version + 1;
  Check(FormatProbe::NeedsProbe(saved, app), L"Another probe version is probed again");
  saved->probeVersion = FormatProbe::Version;
  Check(FormatProbe::NeedsProbe(saved, L"2.0.1"), L"An upgraded app probes again");

  PlayerSettings settings;
  Check(!LibraryStore::ParseSettings("{\"Mode\":1}").formatCapabilities, L"Old settings load without capabilities");
  settings.formatCapabilities = FormatCapabilities{ 1, L"2.0.0", { L".flac", L".mp3" } };
  const std::string written = LibraryStore::SerializeSettings(settings);
  const PlayerSettings read = LibraryStore::ParseSettings(written);
  Check(read.formatCapabilities && read.formatCapabilities->probeVersion == 1 && read.formatCapabilities->appVersion == L"2.0.0" &&
          read.formatCapabilities->audioExtensions == settings.formatCapabilities->audioExtensions &&
          LibraryStore::SerializeSettings(read) == written,
    L"Capabilities round-trip through settings.json");
  for (const char* malformed : { "{\"FormatCapabilities\":[]}", "{\"FormatCapabilities\":{\"ProbeVersion\":\"1\",\"AppVersion\":\"2.0.0\",\"AudioExtensions\":[\".mp3\"]}}",
         "{\"FormatCapabilities\":{\"ProbeVersion\":1,\"AppVersion\":\"2.0.0\",\"AudioExtensions\":[1]}}",
         "{\"FormatCapabilities\":{\"ProbeVersion\":1,\"AudioExtensions\":[\".mp3\"]}}" }) {
    Check(!LibraryStore::ParseSettings(malformed).formatCapabilities, L"Malformed capabilities are probed again: " + Widen(malformed));
  }
  const PlayerSettings mixed = LibraryStore::ParseSettings("{\"FormatCapabilities\":null,\"Future\":1,\"Volume\":0.5}");
  Check(!mixed.formatCapabilities && mixed.volume == 0.5 && LibraryStore::SerializeSettings(mixed).find("\"Future\": 1") != std::string::npos,
    L"A null capabilities member leaves the other settings and unknown members intact");

  AudioFiles::SetSupported({});
  Check(AudioFiles::IsSupported(L"C:\\a.MP3") && !AudioFiles::IsSupported(L"C:\\a.flac") && AudioFiles::SupportedPatterns() ==
          L"*.mp3;*.pcm;*.raw;*.wav;*.wma",
    L"The baseline gate refuses undetected candidates");
  AudioFiles::SetSupported({ L".flac" });
  Check(AudioFiles::IsSupported(L"C:\\a.FLAC") && AudioFiles::SupportedPatterns().find(L"*.flac;") == 0, L"A detected type passes the gate");
  AudioFiles::SetSupported({});
  const std::string playlist = "{\"Id\":\"f8e7aabe-e628-43d5-b17c-089467e7a3ab\",\"Name\":\"P\",\"Tracks\":["
    "{\"Id\":\"e26c5125-80d4-4f5e-b495-703bff79642c\",\"FilePath\":\"C:\\\\Music\\\\a.flac\",\"DurationSeconds\":1}]}";
  Check(LibraryStore::ParsePlaylist(playlist).tracks.size() == 1, L"Saved tracks of an undetected type still load");
  const std::wstring flac = Path(L"song.flac");
  WriteBytes(flac, "fLaC");
  Check(TrackImporter::Import({ flac }, {}, PlayerSettings{}, NewCancelToken()).tracks.empty(), L"Undetected types are not imported");

  const ULONGLONG started = GetTickCount64();
  const std::vector<std::wstring> detected = FormatProbe::DetectAudio();
  const ULONGLONG elapsed = GetTickCount64() - started;
  const bool hasBaseline = std::includes(detected.begin(), detected.end(), baseline.begin(), baseline.end());
  Check(hasBaseline && detected == FormatProbe::Normalize(detected), L"The real probe holds the baseline and is normalised");
  std::wstring list;
  for (const std::wstring& extension : detected) list += L" " + extension;
  Print(L"Detected audio formats (" + std::to_wstring(elapsed) + L" ms):" + list);
  Print(L"Format probe passed.");
}

// ===================== Editing =======================

// MPEG-1 Layer III, 128 kbit/s, 44.1 kHz frames of 417 bytes with a varying payload.
std::string Mp3(int frames)
{
  std::string bytes;
  for (int f = 0; f < frames; ++f) {
    bytes += "\xFF\xFB\x90\x64";
    for (int i = 0; i < 413; ++i) bytes.push_back(static_cast<char>((f * 31 + i * 7) & 0xFF));
  }
  return bytes;
}

std::string Png(UINT size)
{
  using Microsoft::WRL::ComPtr;
  ComPtr<IWICImagingFactory> factory;
  CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory));
  ComPtr<IStream> stream;
  CreateStreamOnHGlobal(nullptr, TRUE, &stream);
  ComPtr<IWICBitmapEncoder> encoder;
  factory->CreateEncoder(GUID_ContainerFormatPng, nullptr, &encoder);
  encoder->Initialize(stream.Get(), WICBitmapEncoderNoCache);
  ComPtr<IWICBitmapFrameEncode> frame;
  encoder->CreateNewFrame(&frame, nullptr);
  frame->Initialize(nullptr);
  frame->SetSize(size, size);
  WICPixelFormatGUID format = GUID_WICPixelFormat32bppBGRA;
  frame->SetPixelFormat(&format);
  std::vector<BYTE> pixels(static_cast<size_t>(size) * size * 4, 0x80);
  frame->WritePixels(size, size * 4, static_cast<UINT>(pixels.size()), pixels.data());
  frame->Commit();
  encoder->Commit();
  STATSTG stat{};
  stream->Stat(&stat, STATFLAG_NONAME);
  std::string bytes(static_cast<size_t>(stat.cbSize.QuadPart), '\0');
  const LARGE_INTEGER start{};
  stream->Seek(start, STREAM_SEEK_SET, nullptr);
  ULONG read = 0;
  stream->Read(bytes.data(), static_cast<ULONG>(bytes.size()), &read);
  return bytes;
}

// The bytes of a RIFF WAVE file's data chunk.
std::string DataChunk(const std::string& wave)
{
  size_t at = 12;
  while (at + 8 <= wave.size()) {
    const uint32_t size = static_cast<uint8_t>(wave[at + 4]) | static_cast<uint8_t>(wave[at + 5]) << 8 |
      static_cast<uint8_t>(wave[at + 6]) << 16 | static_cast<uint32_t>(static_cast<uint8_t>(wave[at + 7])) << 24;
    if (wave.compare(at, 4, "data") == 0) return wave.substr(at + 8, size);
    at += 8 + size + (size & 1);
  }
  return {};
}

bool ThrowsMessage(const std::function<void()>& action, const std::wstring& fragment)
{
  try {
    action();
  } catch (const AppError& error) {
    return error.Message().find(fragment) != std::wstring::npos;
  }
  return false;
}

void TestEditing()
{
  const std::wstring folder = Path(L"edit \u7f16\u8f91");
  CreateDirectoryW(folder.c_str(), nullptr);
  const auto at = [&](const std::wstring& name) { return CombinePath(folder, name); };

  // WAV tags: payload byte-identical, values readable, no staging files left.
  const std::wstring wave = at(L"\u6b4c.wav");
  const std::string original = Wave(8000, 2, 16, 0.5);
  WriteBytes(wave, original);
  MetadataEdit tagsOnly;
  tagsOnly.title = L"T\u00edtulo";
  tagsOnly.artist = L"Artist \u6b4c\u624b";
  tagsOnly.album = L"Album";
  std::vector<EditedFile> saved;
  const FileEditResult result = AudioFileEditor::Apply({ wave }, tagsOnly, [&](const std::vector<EditedFile>& files) { saved = files; });
  const Tags::BasicTags wavTags = Tags::Read(wave);
  Check(wavTags.title == L"T\u00edtulo" && wavTags.performers.size() == 1 && wavTags.performers[0] == L"Artist \u6b4c\u624b" &&
          wavTags.album == L"Album",
    L"WAV Title, Artist and Album written");
  Check(DataChunk(ReadFileBytes(wave)) == DataChunk(original), L"WAV audio payload preserved byte for byte");
  Check(saved.size() == 1 && saved[0].filePath == wave && saved[0].size == static_cast<long long>(FileSize(wave)) &&
          result.warnings.empty(),
    L"References receive the edited path and size");
  Check(CountFiles(folder, L"*.wplayer-*") == 0, L"No temporary or backup files remain");

  // Clearing a tag with a checked, empty value.
  MetadataEdit clear;
  clear.artist = L"";
  AudioFileEditor::Apply({ wave }, clear, nullptr);
  Check(Tags::Read(wave).performers.empty() && Tags::Read(wave).title == L"T\u00edtulo", L"Empty Artist clears only that tag");

  // MP3 with a front cover: the frames follow the new ID3v2 tag unchanged.
  const std::wstring mp3 = at(L"song.mp3");
  const std::string frames = Mp3(40);
  WriteBytes(mp3, frames);
  MetadataEdit cover;
  cover.title = L"Cover song";
  cover.artwork = Png(8);
  AudioFileEditor::Apply({ mp3 }, cover, nullptr);
  const std::string edited = ReadFileBytes(mp3);
  Check(edited.compare(0, 3, "ID3") == 0 && edited.size() > frames.size() &&
          edited.compare(edited.size() - frames.size(), frames.size(), frames) == 0,
    L"MP3 frames preserved after the ID3v2 tag");
  const std::vector<Tags::Picture> pictures = Tags::ReadPictures(mp3);
  Check(pictures.size() == 1 && pictures[0].data == *cover.artwork && pictures[0].type == L"Front Cover", L"Front cover embedded");
  {
    // Artwork and lyrics load concurrently when a track is selected.
    std::atomic<bool> stop = false;
    std::thread artwork([&] {
      while (!stop) Tags::ReadPictures(mp3);
    });
    std::wstring warning;
    for (int i = 0; i < 300 && warning.empty(); i++) warning = Lyrics::Load(mp3, NewCancelToken()).warning;
    stop = true;
    artwork.join();
    Check(warning.empty(), L"Reading tags does not block the lyrics read of the same file: " + warning);
  }
  MetadataEdit again;
  again.artwork = Png(4);
  Check(ThrowsMessage([&] { AudioFileEditor::Apply({ mp3 }, again, nullptr); }, L"Artwork already exists"),
    L"Existing artwork needs explicit replacement");
  Check(ReadFileBytes(mp3) == edited && CountFiles(folder, L"*.wplayer-*") == 0, L"Refused artwork leaves the file untouched");

  // Rollback when the playlist references cannot be saved.
  MetadataEdit rename;
  rename.fileName = L"renamed";
  rename.title = L"Changed";
  const std::string before = ReadFileBytes(wave);
  WriteBytes(at(L"\u6b4c.lrc"), "[00:01]x");
  bool threw = false;
  try {
    AudioFileEditor::Apply({ wave }, rename, [](const std::vector<EditedFile>&) { throw AppError(L"disk full"); });
  } catch (const AppError& error) {
    threw = error.Message() == L"No file edits were kept. disk full";
  }
  Check(threw, L"Reference failure reported as a full rollback");
  Check(ReadFileBytes(wave) == before && !FileExists(at(L"renamed.wav")) && !FileExists(at(L"renamed.lrc")),
    L"Rollback restores the original bytes and name");
  Check(CountFiles(folder, L"*.wplayer-*") == 0, L"Rollback removes staging files");

  // Rename copies the sidecar and never overwrites.
  MetadataEdit nameOnly;
  nameOnly.fileName = L"renamed";
  AudioFileEditor::Apply({ wave }, nameOnly, nullptr);
  Check(FileExists(at(L"renamed.wav")) && !FileExists(wave) && ReadFileBytes(at(L"renamed.wav")) == before,
    L"Rename moves the audio file unchanged");
  Check(FileExists(at(L"\u6b4c.lrc")) && ReadFileBytes(at(L"renamed.lrc")) == "[00:01]x", L"Sidecar copied, original kept");
  WriteBytes(at(L"taken.wav"), original);
  MetadataEdit collide;
  collide.fileName = L"taken";
  Check(ThrowsMessage([&] { AudioFileEditor::Apply({ at(L"renamed.wav") }, collide, nullptr); }, L"already in use"),
    L"Rename onto an existing file refused");
  WriteBytes(at(L"other.wav"), original);
  WriteBytes(at(L"other.lrc"), "y");
  collide.fileName = L"other2";
  WriteBytes(at(L"other2.lrc"), "z");
  Check(ThrowsMessage([&] { AudioFileEditor::Apply({ at(L"other.wav") }, collide, nullptr); }, L"lyrics file already uses"),
    L"Existing destination sidecar blocks the rename");

  // Downloaded lyrics replace a sidecar only when asked to.
  MetadataEdit lyrics;
  lyrics.lyrics = L"[00:01.00]\u65b0";
  Check(ThrowsMessage([&] { AudioFileEditor::Apply({ at(L"other.wav") }, lyrics, nullptr); }, L"Lyrics already exist"),
    L"Existing sidecar needs explicit replacement");
  lyrics.replaceLyrics = true;
  AudioFileEditor::Apply({ at(L"other.wav") }, lyrics, nullptr);
  Check(ReadFileBytes(at(L"other.lrc")) == Narrow(L"[00:01.00]\u65b0"), L"Sidecar replaced as UTF-8");

  // Validation before anything is written.
  MetadataEdit title;
  title.title = L"x";
  Check(ThrowsMessage([&] { AudioFileEditor::Apply({ at(L"renamed.wav"), at(L"other.wav") }, title, nullptr); }, L"single file"),
    L"Title is single-file only");
  const std::wstring raw = at(L"pcm.raw");
  WriteBytes(raw, std::string(64, '\x10'));
  Check(ThrowsMessage([&] { AudioFileEditor::Apply({ raw }, title, nullptr); }, L"RAW/PCM"), L"RAW has no tags");
  MetadataEdit device;
  device.fileName = L"COM1";
  Check(ThrowsMessage([&] { AudioFileEditor::Apply({ raw }, device, nullptr); }, L"valid file name"), L"Device names refused");
  device.fileName = L"a/b";
  Check(ThrowsMessage([&] { AudioFileEditor::Apply({ raw }, device, nullptr); }, L"valid file name"), L"Folder separators refused");
  Check(Throws([] { AudioFileEditor::ValidateArtwork("GIF89a not really"); }), L"Non-JPEG/PNG artwork refused");
  Check(Throws([] { AudioFileEditor::ValidateArtwork(Png(4100)); }), L"Artwork over 4096 pixels refused");
  Print(L"Editing passed.");
}

// ===================== Online =======================

void TestOnline()
{
  Check(SongMatching::Normalize(L"\uFF28\uFF45llo, World! 01") == L"helloworld01", L"NFKC, punctuation and case normalized");
  Check(SongMatching::Normalize(L"\u5468\u6770\u502b") == L"\u5468\u6770\u502b", L"CJK letters kept");
  Check(SongMatching::Artists(L"B & a\uFF1BC") == L"a|b|c", L"Artist credits split and sorted");

  Track untagged;
  untagged.filePath = L"C:\\m\\03 - The Band - Song Name.mp3";
  const SongQuery fromName = SongQuery::FromTrack(untagged);
  Check(fromName.title == L"Song Name" && fromName.artist == L"The Band", L"File name hints and track numbers");
  untagged.filePath = L"C:\\m\\1999 - Party.mp3";
  Check(SongQuery::FromTrack(untagged).title == L"Party" && SongQuery::FromTrack(untagged).artist == L"1999",
    L"Four-digit numbers are not track numbers");

  SongQuery query{ L"Song", L"Artist", L"", 200 };
  const auto song = [](long long id, const wchar_t* title, const wchar_t* artist, const wchar_t* album, double duration, bool timed) {
    SongCandidate candidate;
    candidate.id = id;
    candidate.title = title;
    candidate.artist = artist;
    candidate.album = album;
    candidate.duration = duration;
    if (timed) candidate.syncedLyrics = L"[00:01]x";
    return candidate;
  };
  std::vector<SongMatch> ranked = SongMatching::Rank(query, { song(1, L"Other", L"Artist", L"A", 200, false),
    song(2, L"Song", L"Artist", L"A", 202, false), song(3, L"song!", L"artist", L"A", 199, true) });
  Check(ranked.size() == 3 && ranked[0].song.id == 3 && ranked[1].song.id == 2 && ranked[2].song.id == 1,
    L"Ranking by score, timed lyrics first on ties");
  std::optional<SongCandidate> chosen = SongMatching::Automatic(query, ranked);
  Check(chosen && chosen->id == 3, L"Closest duration chosen within one album");
  ranked = SongMatching::Rank(query, { song(2, L"Song", L"Artist", L"A", 201, false), song(4, L"Song", L"Artist", L"B", 200, false) });
  Check(!SongMatching::Automatic(query, ranked), L"Conflicting albums need review");
  query.album = L"B";
  chosen = SongMatching::Automatic(query, ranked);
  Check(chosen && chosen->id == 4, L"A known album resolves the conflict");
  Check(!SongMatching::Automatic(query, SongMatching::Rank(query, { song(5, L"Song", L"Artist", L"B", 204, false) })),
    L"More than three seconds apart is uncertain");
  Check(!SongMatching::Automatic({ L"Song", L"", L"", 200 }, ranked), L"Unknown artist needs review");
  Check(!SongMatching::Automatic({ L"Song", L"Artist", L"", 0 }, ranked), L"Unknown duration needs review");
  Check(SongMatch{ song(1, L"T", L"A", L"B", 61, true), 0.875 }.Description() ==
          L"88% match score  |  T  /  A  /  B  /  1:01  [timed lyrics]",
    L"Match description");

  const std::vector<SongCandidate> parsed = OnlineSongs::ParseSearch(
    R"([{"id":7,"trackName":"Song","artistName":"Artist","albumName":"A","duration":200.5,"syncedLyrics":"[00:01]x","plainLyrics":null},)"
    R"({"id":7,"trackName":"Duplicate"},{"id":0,"trackName":"Zero"},{"id":8,"trackName":""},{"id":9.5,"trackName":"Fraction"},)"
    R"({"id":10,"trackName":"Plain","plainLyrics":"x","instrumental":true}])");
  Check(parsed.size() == 2 && parsed[0].id == 7 && parsed[0].duration == 200.5 && parsed[0].syncedLyrics == L"[00:01]x" &&
          parsed[1].id == 10 && parsed[1].instrumental && parsed[1].LyricsText() == L"x",
    L"LRCLIB candidates parsed, invalid and duplicate ids skipped");
  Check(Throws([] { OnlineSongs::ParseSearch(R"({"id":1})"); }), L"Non-array search response refused");
  Check(Throws([] { OnlineSongs::ParseSearch(R"([{"id":0,"trackName":"x"}])"); }), L"No valid candidates is an error");
  Check(OnlineSongs::SearchUrl({ L"a b&\u00fc", L"", L"X", 0 }) ==
          L"https://lrclib.net/api/search?track_name=a%20b%26%C3%BC&album_name=X",
    L"Search URL escaping");
  const std::vector<std::wstring> releases = OnlineSongs::MatchingReleases(
    R"({"releases":[{"id":"6f2c5e4b-1d3a-4b5c-9d8e-0a1b2c3d4e5f","title":"Album!","artist-credit":[{"name":"A"},{"name":"B"}]},)"
    R"({"id":"not-a-guid","title":"Album","artist-credit":[{"name":"A; B"}]},)"
    R"({"id":"7f2c5e4b-1d3a-4b5c-9d8e-0a1b2c3d4e5f","title":"Other","artist-credit":[{"name":"A; B"}]}]})",
    song(1, L"T", L"A; B", L"album", 1, false));
  Check(releases.size() == 1 && releases[0] == L"6f2c5e4b-1d3a-4b5c-9d8e-0a1b2c3d4e5f", L"Exact release title and credits");
  Check(OnlineSongs::Allowed(L"https://lrclib.net/api/search?x=1", false) && OnlineSongs::Allowed(L"https://musicbrainz.org/ws/2/", false),
    L"Lookup hosts allowed");
  Check(!OnlineSongs::Allowed(L"http://lrclib.net/", false) && !OnlineSongs::Allowed(L"https://lrclib.net:8443/", false) &&
          !OnlineSongs::Allowed(L"https://user@lrclib.net/", false) && !OnlineSongs::Allowed(L"https://example.com/", true),
    L"Plain HTTP, other ports, credentials and other hosts refused");
  Check(OnlineSongs::Allowed(L"https://ia800.us.archive.org/x.jpg", true) && !OnlineSongs::Allowed(L"https://coverartarchive.org/x", false),
    L"Archive hosts only for artwork");

  const std::vector<SongCandidate> netEase = OnlineSongs::ParseNetEaseSearch(
    R"({"code":200,"result":{"songs":[{"id":11,"name":" Song ","ar":[{"name":"A"},{"name":"B"}],"al":{"name":"Album"},"dt":200500},)"
    R"({"id":11,"name":"Duplicate"},{"id":0,"name":"Zero"},{"id":12,"name":""},{"id":1.5,"name":"Fraction"},"x",)"
    R"({"id":13,"name":"Bare"}]}})");
  Check(netEase.size() == 2 && netEase[0].id == 11 && netEase[0].netEase && netEase[0].title == L"Song" && netEase[0].artist == L"A / B" &&
          netEase[0].album == L"Album" && netEase[0].duration == 200.5 && netEase[1].id == 13 && netEase[1].artist.empty(),
    L"NetEase candidates parsed, invalid and duplicate ids skipped");
  Check(OnlineSongs::ParseNetEaseSearch(R"({"code":200,"result":{}})").empty() &&
          OnlineSongs::ParseNetEaseSearch(R"({"code":200,"result":{"songCount":0}})").empty(),
    L"NetEase without songs is no results");
  Check(Throws([] { OnlineSongs::ParseNetEaseSearch(R"({"code":-460,"message":"blocked"})"); }) &&
          Throws([] { OnlineSongs::ParseNetEaseSearch(R"([])"); }),
    L"NetEase error codes refused");
  Check(OnlineSongs::NetEaseSearchUrl({ L" a&b ", L"C", L"Album", 0 }) ==
          L"https://music.163.com/api/cloudsearch/pc?type=1&offset=0&limit=20&s=a%26b%20C",
    L"NetEase search sends only title and artist");
  Check(OnlineSongs::Allowed(OnlineSongs::NetEaseSearchUrl({ L"x", L"", L"", 0 }), false) &&
          OnlineSongs::Allowed(OnlineSongs::NetEaseLyricUrl(5), false) && !OnlineSongs::Allowed(L"https://music.163.com/x", true) &&
          !OnlineSongs::Allowed(L"http://music.163.com/api", false) && !OnlineSongs::Allowed(L"https://p1.music.126.net/x.jpg", true),
    L"NetEase allowed only for lookups over HTTPS");
  SongCandidate lyric = song(11, L"T", L"A", L"B", 1, false);
  OnlineSongs::ParseNetEaseLyric(
    "{\"code\":200,\"lrc\":{\"lyric\":\"{\\\"t\\\":0,\\\"c\\\":[{\\\"tx\\\":\\\"credit\\\"}]}\\n[00:01.50]one\\r\\n[00:03.000]two\\n\"}}", lyric);
  Check(lyric.syncedLyrics == L"[00:01.50]one\n[00:03.000]two" && lyric.plainLyrics.empty() && !lyric.instrumental,
    L"NetEase timed lyrics without JSON credit lines");
  lyric = song(11, L"T", L"A", L"B", 1, false);
  OnlineSongs::ParseNetEaseLyric(R"({"code":200,"lrc":{"lyric":"one\ntwo"}})", lyric);
  Check(lyric.plainLyrics == L"one\ntwo" && lyric.syncedLyrics.empty(), L"NetEase untimed lyrics are plain");
  lyric = song(11, L"T", L"A", L"B", 1, false);
  OnlineSongs::ParseNetEaseLyric(R"({"code":200,"nolyric":true,"lrc":{"lyric":"[00:00]x"}})", lyric);
  Check(lyric.instrumental && lyric.LyricsText().empty(), L"NetEase instrumental");
  lyric = song(11, L"T", L"A", L"B", 1, false);
  OnlineSongs::ParseNetEaseLyric(R"({"code":200,"uncollected":true})", lyric);
  Check(lyric.LyricsText().empty() && !lyric.instrumental, L"NetEase missing lyrics");
  Check(Throws([] {
    SongCandidate s;
    OnlineSongs::ParseNetEaseLyric(R"({"code":404})", s);
  }), L"NetEase lyric error refused");

  const auto fromNetEase = [&](SongCandidate candidate) {
    candidate.netEase = true;
    return candidate;
  };
  Check(SongCandidate(fromNetEase(song(1, L"T", L"A", L"B", 61, true))).Description() ==
          L"T  /  A  /  B  /  1:01  [timed lyrics]  [NetEase]",
    L"NetEase description");
  query = { L"Song", L"Artist", L"", 200 };
  ranked = SongMatching::Rank(query, { song(2, L"Song", L"Artist", L"A", 201, false), fromNetEase(song(20, L"Song", L"Artist", L"Hits", 200, true)),
    fromNetEase(song(21, L"Song", L"Artist", L"Live", 200, false)) });
  chosen = SongMatching::Automatic(query, ranked);
  Check(chosen && chosen->id == 2 && !chosen->netEase && chosen->album == L"A" && chosen->syncedLyrics == L"[00:01]x",
    L"LRCLIB decides the album and borrows NetEase lyrics");
  ranked = SongMatching::Rank(query, { song(2, L"Song", L"Artist", L"A", 201, true), song(3, L"Song", L"Artist", L"A", 200, false) });
  chosen = SongMatching::Automatic(query, ranked);
  Check(chosen && chosen->id == 3 && chosen->LyricsText().empty(), L"LRCLIB-only lyrics are not borrowed");
  ranked = SongMatching::Rank(query, { fromNetEase(song(20, L"Song", L"Artist", L"Hits", 200, true)) });
  chosen = SongMatching::Automatic(query, ranked);
  Check(chosen && chosen->id == 20 && chosen->netEase, L"NetEase used when LRCLIB has no exact match");
  ranked = SongMatching::Rank(query, { fromNetEase(song(20, L"Song", L"Artist", L"Hits", 200, true)),
    fromNetEase(song(21, L"Song", L"Artist", L"Live", 200, false)) });
  Check(!SongMatching::Automatic(query, ranked), L"Conflicting NetEase albums need review");
  Print(L"Online passed.");
}

void TestReorderingAndWinsap()
{
  const std::vector<int> items{ 1, 2, 3, 4, 5 };
  Check(Reordering::Move(items, { 4, 2 }, 0) == std::vector<int>{ 2, 4, 1, 3, 5 }, L"Dragged block keeps list order at the top");
  Check(Reordering::Move(items, { 1, 2 }, 4) == std::vector<int>{ 3, 4, 1, 2, 5 }, L"Insertion counts unselected items before it");
  Check(Reordering::Move(items, { 1 }, 5) == std::vector<int>{ 2, 3, 4, 5, 1 }, L"Insertion after the last item");
  Check(Throws([&] { Reordering::Move(items, { 9 }, 1); }, AppError::Kind::General) &&
          Throws([&] { Reordering::Move(items, { 1 }, 6); }, AppError::Kind::General),
    L"Stale drags refused");

  const std::wstring install = CombinePath(root, L"Program\\wavedsp");
  SHCreateDirectoryExW(nullptr, CombinePath(install, L"WPlayer").c_str(), nullptr);
  SHCreateDirectoryExW(nullptr, CombinePath(install, L"WinSap").c_str(), nullptr);
  const std::wstring installed = CombinePath(install, L"WinSap\\winsap.exe");
  WriteBytes(installed, "MZ");
  const auto found = WinsapLauncher::FindExecutable(L"", CombinePath(install, L"WPlayer"), CombinePath(install, L"WPlayer"));
  Check(found && EqualsIgnoreCase(*found, installed), L"Installed WinSap found beside WPlayer");
  const std::wstring configured = CombinePath(root, L"custom.exe");
  WriteBytes(configured, "MZ");
  Check(WinsapLauncher::FindExecutable(configured, CombinePath(install, L"WPlayer")) == configured, L"Configured WinSap path wins");
  Print(L"Reordering and WinSap passed.");
}

} // namespace

int wmain()
{
  CoInitializeEx(nullptr, COINIT_MULTITHREADED);
  const std::wstring artifacts = FullPath(std::wstring(WPLAYER_SOURCE_DIR) + L"\\artifacts");
  root = CombinePath(artifacts, L"native-tests\\" + std::to_wstring(GetCurrentProcessId()) + L" \u97f3\u9891");
  SHCreateDirectoryExW(nullptr, root.c_str(), nullptr);
  try {
    TestStorage();
    TestFormats();
    TestOrder();
    TestPcm();
    TestLyrics();
    TestImport();
    TestFormatProbe();
    TestEditing();
    TestOnline();
    TestReorderingAndWinsap();
  } catch (const AppError& error) {
    Check(false, L"Unexpected error: " + error.Message());
  } catch (const std::exception& error) {
    Check(false, L"Unexpected exception: " + Widen(error.what()));
  }
  Print(std::to_wstring(assertions) + L" assertions, " + std::to_wstring(failures) + L" failures.");
  // Fixtures stay on disk after a failure so the files can be inspected.
  if (failures == 0) {
    std::error_code ignored;
    std::filesystem::remove_all(root, ignored);
  }
  CoUninitialize();
  return failures == 0 ? 0 : 1;
}
