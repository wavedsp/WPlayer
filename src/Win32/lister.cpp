/************************************************************************
 *
 *  WPlayer - Total Commander Lister Plugin
 *
 *  FILE:      lister.cpp
 *
 *  PURPOSE:   WPlayer.wlx64, WPlayer's file information, lyrics and
 *             playback controls inside Total Commander's Lister (F3) and
 *             Quick View (Ctrl+Q). It plays the file Lister shows and
 *             nothing else: no playlist and no library.
 *
 *             Lister subclasses the window ListLoad returns to catch its
 *             own keys (Esc, N, P, 1-7 ...), so the view keeps only the
 *             plugin's shortcuts and posts every other key to that window.
 *
 *             The code runs inside Total Commander: nothing here may change
 *             process-wide state, and no exception may leave an export.
 *
 *             The volume lives in the [WPlayer] section of the ini file
 *             Lister names in ListSetDefaultParams. The format of raw PCM
 *             files is WPlayer's own setting, which is only read.
 *
 *  Update:    2026.12 Created
 *
 ************************************************************************/

#include "artwork.h"
#include "formatprobe.h"
#include "graphics.h"
#include "importer.h"
#include "lyrics.h"
#include "mainpanels.h"
#include "models.h"
#include "playback.h"
#include "theme.h"

#include <windows.h>
#include <windowsx.h>
#include <commctrl.h>
#include <delayimp.h>
#include <objbase.h>

#include <algorithm>
#include <cmath>
#include <deque>
#include <iterator>
#include <memory>
#include <mutex>
#include <string>
#include <system_error>
#include <thread>
#include <vector>

extern "C" IMAGE_DOS_HEADER __ImageBase;

namespace wplayer {

namespace {

// ===================== Lister plugin interface (listplug.h) =======================

constexpr int lc_newparams = 2;
constexpr int lcp_darkmode = 128;
constexpr WORD itm_focus = 0xFFF8;

constexpr int LISTPLUGIN_OK = 0;
constexpr int LISTPLUGIN_ERROR = 1;

// ===================== Plugin constants =======================

constexpr wchar_t ClassName[] = L"WPlayer.Lister";
constexpr wchar_t Section[] = L"WPlayer";

constexpr UINT ResultMessage = WM_APP + 1;   // a worker finished reading
constexpr UINT MenuMessage = WM_APP + 2;     // open the menu at lParam (screen)
constexpr UINT SaveTimer = 1;                // saves the volume once it settles
constexpr UINT PositionTimer = 2;
constexpr double SeekStep = 5;               // seconds
constexpr double VolumeStep = 0.05;

enum Command { PlayCommand = 100, StopCommand, BackCommand, ForwardCommand, MuteCommand };

std::wstring iniPath;            // from ListSetDefaultParams; empty keeps the volume for the session only
HMODULE tagLibrary = nullptr;    // the plugin's own tag.dll

HINSTANCE Module() { return reinterpret_cast<HINSTANCE>(&__ImageBase); }

int ReadNumber(const wchar_t* key, int fallback)
{
  return iniPath.empty() ? fallback : static_cast<int>(GetPrivateProfileIntW(Section, key, fallback, iniPath.c_str()));
}

void WriteNumber(const wchar_t* key, int value)
{
  if (!iniPath.empty()) WritePrivateProfileStringW(Section, key, std::to_wstring(value).c_str(), iniPath.c_str());
}

std::wstring FromAnsi(const char* text)
{
  const int length = MultiByteToWideChar(CP_ACP, 0, text, -1, nullptr, 0);
  if (length <= 0) return {};
  std::wstring wide(static_cast<size_t>(length), L'\0');
  MultiByteToWideChar(CP_ACP, 0, text, -1, wide.data(), length);
  wide.resize(static_cast<size_t>(length) - 1);
  return wide;
}

// Every type WPlayer can know; ListLoad declines those Windows cannot decode
// here. MULTIMEDIA puts the plugin ahead of Lister's internal player.
std::string DetectString()
{
  std::string text;
  for (const auto* list : { &FormatProbe::Baseline(), &FormatProbe::Candidates() }) {
    for (const std::wstring& extension : *list) {
      text += (text.empty() ? "MULTIMEDIA & (EXT=\"" : " | EXT=\"") + Narrow(ToUpperInvariant(extension.substr(1))) + "\"";
    }
  }
  return text + ")";
}

// Not through a LibraryStore, which would create WPlayer's folder and back up a damaged file.
PlayerSettings ReadSettings()
{
  try {
    const std::wstring path = CombinePath(LibraryStore::DefaultRoot(), L"settings.json");
    if (!FileExists(path)) return {};
    PlayerSettings settings = LibraryStore::ParseSettings(ReadFileBytes(path));
    settings.Validate();
    return settings;
  }
  catch (const std::exception&) {
    return {};
  }
}

// ===================== Reading on worker threads =======================

struct Result {
  CancelToken token;
  TrackPtr track;                                // tags and format
  std::wstring warning;                          // why there is no track
  std::shared_ptr<const ImageFrame> cover;
  std::shared_ptr<LyricsDocument> lyrics;
};

// Shared by the window and its workers, which may outlive it.
struct Channel {
  std::mutex lock;
  HWND window = nullptr;   // null once the window is gone
  std::deque<Result> results;

  void Post(Result result)
  {
    if (result.token->load()) return;
    const std::lock_guard guard(lock);
    if (!window) return;
    results.push_back(std::move(result));
    PostMessageW(window, ResultMessage, 0, 0);
  }
};

struct ComApartment {
  ComApartment() : result(CoInitializeEx(nullptr, COINIT_MULTITHREADED)) {}
  ~ComApartment() { if (SUCCEEDED(result)) CoUninitialize(); }
  ComApartment(const ComApartment&) = delete;
  ComApartment& operator=(const ComApartment&) = delete;
  const HRESULT result;
};

// The tags, then the lyrics, then the cover, each shown as soon as it is read.
void ReadDetails(std::shared_ptr<Channel> channel, std::wstring path, PlayerSettings settings, CancelToken token)
{
  try {
    const ComApartment com;
    const ImportResult imported = TrackImporter::Import({ path }, {}, settings, token);
    Result tags;
    tags.token = token;
    if (!imported.tracks.empty()) tags.track = imported.tracks.front();
    else if (!imported.warnings.empty()) tags.warning = imported.warnings.front();
    channel->Post(std::move(tags));

    Result lyrics;
    lyrics.token = token;
    lyrics.lyrics = std::make_shared<LyricsDocument>(Lyrics::Load(path, token));
    channel->Post(std::move(lyrics));

    Result cover;
    cover.token = token;
    cover.cover = Artwork::Load(path, token).image;
    if (cover.cover) channel->Post(std::move(cover));
  }
  catch (...) {
    // Replaced by another file, or out of memory: playback goes on without
    // the details, and an exception must not end Total Commander.
  }
}

// ===================== Viewer =======================

class Viewer {
public:
  Viewer(int showFlags, bool quickView) : flags(showFlags), quick(quickView) {}

  static Viewer* From(HWND handle)
  {
    wchar_t name[32]{};
    if (!handle || !GetClassNameW(handle, name, static_cast<int>(std::size(name))) || wcscmp(name, ClassName) != 0) return nullptr;
    return reinterpret_cast<Viewer*>(GetWindowLongPtrW(handle, GWLP_USERDATA));
  }

  void Initialize()
  {
    Theme::SetPalette((flags & lcp_darkmode) != 0, AccentScheme::Blue);
    channel->window = window;
    details.Create(window);
    controls.Create(window);
    controls.UseSingleFile();
    for (const HWND child : { details.Handle(), details.lyrics.Handle(), controls.Handle() }) {
      SetWindowSubclass(child, ChildProcedure, 1, reinterpret_cast<DWORD_PTR>(this));
    }
    playback = std::make_unique<PlaybackService>();
    playback->releaseInBackground = true;
    volume = std::clamp(ReadNumber(L"Volume", 75), 0, 100) / 100.0;
    muted = ReadNumber(L"Muted", 0) != 0;
    ApplyVolume();
    Wire();
    Layout();
    viewers.push_back(this);
    SetTimer(window, PositionTimer, 100, nullptr);
  }

  void Open(const std::wstring& file)
  {
    token->store(true);
    token = NewCancelToken();
    seeking = false;
    settings = ReadSettings();
    track = std::make_shared<Track>();
    track->filePath = file;
    track->size = static_cast<long long>(FileSize(file));
    lyrics = {};
    ShowLyrics();
    details.SetCover(nullptr);
    details.SetInfo(Describe(*track));
    controls.SetNowPlaying(track->FileName(), false);
    playback->Open(track, settings);
    try {
      std::thread(ReadDetails, channel, file, settings, token).detach();
    }
    catch (const std::system_error&) {
      // It still plays, without its tags.
    }
  }

  void Focus() const { SetFocus(details.Handle()); }

  void SetFlags(int showFlags)
  {
    const int changed = flags ^ showFlags;
    flags = showFlags;
    if (!(changed & lcp_darkmode)) return;
    Theme::SetPalette((flags & lcp_darkmode) != 0, AccentScheme::Blue);
    details.ThemeChanged();
    details.lyrics.ThemeChanged();
    controls.ThemeChanged();
    for (const HWND child : { details.Handle(), details.lyrics.Handle(), controls.Handle() }) InvalidateRect(child, nullptr, FALSE);
  }

  static LRESULT CALLBACK Procedure(HWND handle, UINT message, WPARAM wParam, LPARAM lParam)
  {
    if (message == WM_NCCREATE) {
      auto* created = static_cast<Viewer*>(reinterpret_cast<CREATESTRUCTW*>(lParam)->lpCreateParams);
      created->window = handle;
      SetWindowLongPtrW(handle, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(created));
    }
    auto* viewer = reinterpret_cast<Viewer*>(GetWindowLongPtrW(handle, GWLP_USERDATA));
    if (message == WM_NCDESTROY) {
      SetWindowLongPtrW(handle, GWLP_USERDATA, 0);
      delete viewer;
      return DefWindowProcW(handle, message, wParam, lParam);
    }
    LRESULT result = 0;
    bool handled = false;
    if (viewer) Guarded([&] { handled = viewer->Handle(message, wParam, lParam, result); });
    return handled ? result : DefWindowProcW(handle, message, wParam, lParam);
  }

private:
  template <typename Action> static void Guarded(Action action)
  {
    try {
      action();
    }
    catch (const std::exception&) {
      // Out of memory at worst; the display catches up with the next change.
    }
  }

  void Wire()
  {
    controls.back->onClick = [this] { Guarded([this] { Run(BackCommand); }); };
    controls.stop->onClick = [this] { Guarded([this] { Run(StopCommand); }); };
    controls.play->onClick = [this] { Guarded([this] { Run(PlayCommand); }); };
    controls.forward->onClick = [this] { Guarded([this] { Run(ForwardCommand); }); };
    controls.mute->onClick = [this] { Guarded([this] { Run(MuteCommand); }); };
    controls.volume->onChange = [this](double value) { SetVolume(value); };
    controls.volume->onWheel = [this](int delta) { SetVolume(controls.volume->value + VolumeStep * delta); };
    controls.position->onChange = [this](double value) {
      controls.SetTime(TimeText(value) + L" / " + TimeText(playback->Duration()));
      if (controls.position->dragging) seeking = true;
      else playback->Seek(value);
    };
    controls.position->onRelease = [this] {
      if (!seeking) return;
      seeking = false;
      if (playback) playback->Seek(controls.position->value);
    };
    playback->onChanged = [this] { Guarded([this] { PlaybackChanged(); }); };
    playback->onFailed = [this](const std::wstring&) { Guarded([this] { details.SetInfo(Describe(*track)); }); };
    // Rewound, so Play starts the file again.
    playback->onEnded = [this] { Guarded([this] { playback->Stop(); }); };
  }

  // ===================== Playback =======================

  void PlaybackChanged()
  {
    const bool playing = playback->IsPlaying();
    if (playing && !wasPlaying) {
      details.SetInfo(Describe(*track));
      // Quick View and Lister can show the same file: only the one started
      // last is heard.
      for (Viewer* other : viewers) {
        if (other != this && other->playback->IsPlaying()) other->playback->Toggle();
      }
    }
    wasPlaying = playing;
    controls.SetState(playback->IsOpening() ? L"Opening..." : playing ? L"Playing"
      : playback->Current() && playback->Position() > 0 ? L"Paused" : L"Stopped");
    controls.play->glyph = playing ? 0xE769 : 0xE768;
    controls.play->tooltip = playing ? L"Pause (Space)" : L"Play (Space)";
    controls.Invalidate();
    UpdatePosition();
  }

  void UpdatePosition()
  {
    const double now = playback->Position(), length = playback->Duration();
    const int line = playback->Current() ? lyrics.FindLine(now) : -1;
    if (line != lyricLine) {
      lyricLine = line;
      details.lyrics.SetCurrent(line);
    }
    if (seeking) return;
    Widget& position = *controls.position;
    const double maximum = std::max(1.0, length);
    const double value = std::clamp(now, 0.0, maximum);
    const bool enabled = length > 0 && !playback->IsOpening();
    const bool changed = position.maximum != maximum || position.value != value || position.enabled != enabled;
    position.maximum = maximum;
    position.value = value;
    position.enabled = enabled;
    controls.SetTime(TimeText(now) + L" / " + TimeText(length));
    if (changed) controls.Invalidate();
  }

  void ApplyVolume()
  {
    const double heard = muted ? 0 : volume;
    playback->SetVolume(heard);
    controls.volume->value = heard;
    controls.SetVolumeText(std::to_wstring(std::lround(heard * 100)) + L"%");
    controls.mute->glyph = heard == 0 ? 0xE74F : 0xE767;
    controls.Invalidate();
  }

  void SetVolume(double value)
  {
    volume = std::clamp(value, 0.0, 1.0);
    muted = false;
    VolumeChanged();
  }

  void ToggleMute()
  {
    if (!muted && volume == 0) volume = 0.75;
    else muted = !muted;
    VolumeChanged();
  }

  void VolumeChanged()
  {
    ApplyVolume();
    unsaved = true;
    SetTimer(window, SaveTimer, 500, nullptr);
  }

  void SaveVolume()
  {
    if (!unsaved) return;
    unsaved = false;
    WriteNumber(L"Volume", static_cast<int>(std::lround(volume * 100)));
    WriteNumber(L"Muted", muted ? 1 : 0);
  }

  void Run(int command)
  {
    switch (command) {
    case PlayCommand:
      // Nothing is open after a failure, for example without an audio device.
      if (playback->Current()) playback->Toggle();
      else playback->Open(track, settings);
      break;
    case StopCommand: playback->Stop(); break;
    case BackCommand: playback->Seek(playback->Position() - SeekStep); break;
    case ForwardCommand: playback->Seek(playback->Position() + SeekStep); break;
    case MuteCommand: ToggleMute(); break;
    }
  }

  // ===================== Details =======================

  void TakeResults()
  {
    std::deque<Result> results;
    {
      const std::lock_guard guard(channel->lock);
      results.swap(channel->results);
    }
    for (Result& result : results) {
      if (result.token->load()) continue;
      if (result.track) Merge(*result.track);
      else if (!result.warning.empty()) ShowIssue(result.warning);
      if (result.cover) details.SetCover(result.cover);
      if (result.lyrics) {
        lyrics = std::move(*result.lyrics);
        ShowLyrics();
        UpdatePosition();
      }
    }
  }

  // The engine reports the format it decodes, which wins over the tags'.
  void Merge(const Track& tags)
  {
    track->title = tags.title;
    track->artist = tags.artist;
    track->album = tags.album;
    if (track->durationSeconds <= 0) track->durationSeconds = tags.durationSeconds;
    if (track->sampleRate <= 0) track->sampleRate = tags.sampleRate;
    if (track->channels <= 0) track->channels = tags.channels;
    if (track->bitsPerSample <= 0) track->bitsPerSample = tags.bitsPerSample;
    ShowIssue(tags.issue);
  }

  // A file that plays has no issue worth showing, and a playback error says more.
  void ShowIssue(const std::wstring& issue)
  {
    if (track->issue.empty() && playback->Duration() <= 0) track->issue = issue;
    details.SetInfo(Describe(*track));
  }

  void ShowLyrics()
  {
    lyricLine = -1;
    details.lyrics.SetDocument(&lyrics);
    Layout();
  }

  // ===================== Menu and keyboard =======================

  // Touches nothing of this object after the menu: Lister may close the
  // window while it is open.
  void Menu(POINT at) const
  {
    const HMENU menu = CreatePopupMenu();
    if (!menu) return;
    const UINT loaded = playback->Duration() > 0 ? 0u : static_cast<UINT>(MF_GRAYED);
    AppendMenuW(menu, MF_STRING, PlayCommand, playback->IsPlaying() ? L"&Pause\tSpace" : L"&Play\tSpace");
    AppendMenuW(menu, MF_STRING | loaded, StopCommand, L"&Stop");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING | loaded, BackCommand, L"&Back 5 seconds\tLeft");
    AppendMenuW(menu, MF_STRING | loaded, ForwardCommand, L"&Forward 5 seconds\tRight");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING | (muted ? MF_CHECKED : 0u), MuteCommand, L"&Mute\tM");
    const HWND owner = window;
    const int command = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON, at.x, at.y, 0, owner, nullptr);
    DestroyMenu(menu);
    if (command && IsWindow(owner)) PostMessageW(owner, WM_COMMAND, static_cast<WPARAM>(command), 0);
  }

  // The plugin's own keys; everything else belongs to Lister.
  bool Shortcut(WPARAM key, bool repeated)
  {
    if (GetKeyState(VK_SHIFT) < 0 || GetKeyState(VK_CONTROL) < 0) return false;
    switch (key) {
    case VK_SPACE:
      if (!repeated) Run(PlayCommand);
      return true;
    case 'M':
      if (!repeated) Run(MuteCommand);
      return true;
    case VK_LEFT: Run(BackCommand); return true;
    case VK_RIGHT: Run(ForwardCommand); return true;
    case VK_UP: SetVolume(controls.volume->value + VolumeStep); return true;
    case VK_DOWN: SetVolume(controls.volume->value - VolumeStep); return true;
    }
    return false;
  }

  static LRESULT CALLBACK ChildProcedure(HWND control, UINT message, WPARAM wParam, LPARAM lParam, UINT_PTR id, DWORD_PTR data)
  {
    auto& viewer = *reinterpret_cast<Viewer*>(data);
    switch (message) {
    case WM_KEYDOWN: {
      bool taken = true;
      Guarded([&] { taken = viewer.Shortcut(wParam, (lParam & (1 << 30)) != 0); });
      if (!taken) PostMessageW(viewer.window, message, wParam, lParam);
      return 0;
    }
    case WM_KEYUP:
      PostMessageW(viewer.window, message, wParam, lParam);
      return 0;
    case WM_CHAR:
      // The posted key makes its character again for the plugin window.
      return 0;
    case WM_SETFOCUS:
      // Total Commander 11.57 and later mark the Quick View panel as active.
      if (viewer.quick) {
        PostMessageW(GetParent(viewer.window), WM_COMMAND, MAKEWPARAM(0, itm_focus), reinterpret_cast<LPARAM>(viewer.window));
      }
      break;
    case WM_NCDESTROY:
      RemoveWindowSubclass(control, ChildProcedure, id);
      break;
    }
    return DefSubclassProc(control, message, wParam, lParam);
  }

  // ===================== Window =======================

  void Layout()
  {
    if (!details.Handle() || !controls.Handle()) return;
    RECT client{};
    GetClientRect(window, &client);
    const float scale = controls.Scale();
    const int height = std::min(static_cast<int>(std::lround(ControlsPanel::Height * scale)), static_cast<int>(client.bottom));
    // The tolerance keeps rounding from losing the exact minimum width.
    details.SetArrangement(client.right / scale + 0.001f >= DetailsPanel::BesideMinimumWidth, !lyrics.lines.empty());
    details.Place(0, 0, client.right, client.bottom - height);
    controls.Place(0, client.bottom - height, client.right, height);
  }

  bool Handle(UINT message, WPARAM wParam, LPARAM lParam, LRESULT& result)
  {
    switch (message) {
    case WM_SIZE:
    case WM_DPICHANGED_AFTERPARENT:
      Layout();
      return true;
    case WM_SETFOCUS:
      Focus();
      return true;
    case WM_PARENTNOTIFY:
      if (LOWORD(wParam) == WM_LBUTTONDOWN || LOWORD(wParam) == WM_RBUTTONDOWN || LOWORD(wParam) == WM_MBUTTONDOWN) Focus();
      return false;
    case WM_ERASEBKGND:
      result = 1;
      return true;
    case WM_TIMER:
      if (wParam == PositionTimer) UpdatePosition();
      if (wParam == SaveTimer) {
        KillTimer(window, SaveTimer);
        SaveVolume();
      }
      return true;
    case ResultMessage:
      TakeResults();
      return true;
    case WM_COMMAND:
      if (lParam != 0) return false;
      Run(LOWORD(wParam));
      return true;
    case WM_CONTEXTMENU: {
      POINT at{ GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) };
      if (lParam == -1) {
        at = { 16, 16 };
        ClientToScreen(window, &at);
      }
      PostMessageW(window, MenuMessage, 0, MAKELPARAM(at.x, at.y));
      return true;
    }
    case MenuMessage:
      Menu({ GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) });
      return true;
    case WM_DESTROY: {
      KillTimer(window, PositionTimer);
      KillTimer(window, SaveTimer);
      std::erase(viewers, this);
      token->store(true);
      // Silence first; the engine then goes away on its own thread.
      playback.reset();
      {
        const std::lock_guard guard(channel->lock);
        channel->window = nullptr;
        channel->results.clear();
      }
      SaveVolume();
      return true;
    }
    }
    return false;
  }

  // The plugin windows of this thread that have a playback service.
  static thread_local std::vector<Viewer*> viewers;

  HWND window = nullptr;
  int flags = 0;                 // Lister's ShowFlags
  bool quick = false;            // in the Quick View panel
  bool seeking = false;          // the seek slider is being dragged
  bool wasPlaying = false;
  bool muted = false;
  bool unsaved = false;
  double volume = 0.75;          // kept while muted
  int lyricLine = -1;
  TrackPtr track;
  PlayerSettings settings;       // for the raw PCM format
  LyricsDocument lyrics;
  CancelToken token = NewCancelToken();
  std::shared_ptr<Channel> channel = std::make_shared<Channel>();
  std::unique_ptr<PlaybackService> playback;
  DetailsPanel details;
  ControlsPanel controls;
};

thread_local std::vector<Viewer*> Viewer::viewers;

// Once per process. The DLL stays loaded: its workers and window classes must
// not outlive its code.
bool Prepare()
{
  static const bool ready = [] {
    HMODULE pinned = nullptr;
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_PIN | GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS, ClassName, &pinned)) return false;
    std::wstring file(32768, L'\0');
    file.resize(GetModuleFileNameW(Module(), file.data(), static_cast<DWORD>(file.size())));
    // Windows looks for imports in Total Commander's folder, not the plugin's,
    // so tag.dll is loaded by its full path; without it the plugin declines.
    tagLibrary = LoadLibraryExW(CombinePath(DirectoryName(file), L"tag.dll").c_str(), nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
    if (!tagLibrary) return false;
    INITCOMMONCONTROLSEX common{ sizeof(common), ICC_WIN95_CLASSES };
    InitCommonControlsEx(&common);
    AudioFiles::SetSupported(FormatProbe::DetectAudio());
    WNDCLASSEXW windowClass{ sizeof(windowClass) };
    windowClass.lpfnWndProc = Viewer::Procedure;
    windowClass.hInstance = Module();
    windowClass.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    windowClass.lpszClassName = ClassName;
    return RegisterClassExW(&windowClass) != 0;
  }();
  return ready;
}

// Also asked when Lister forces a plugin (its Image/Multimedia command) or
// moves to the next file: anything but playable audio is left to the others.
bool Playable(const std::wstring& file)
{
  return AudioFiles::IsKnown(file) && Prepare() && AudioFiles::IsSupported(file) && FileExists(file);
}

HWND Load(HWND parent, const std::wstring& file, int flags)
{
  if (!Playable(file)) return nullptr;
  RECT rect{};
  GetClientRect(parent, &rect);
  const bool quick = GetAncestor(parent, GA_ROOT) != parent;
  // The window owns the viewer and WM_NCDESTROY deletes it, also when creation
  // fails halfway; if it fails before that, the few bytes are left behind.
  auto* viewer = new Viewer(flags, quick);
  const HWND window = CreateWindowExW(0, ClassName, L"", WS_CHILD | WS_VISIBLE | WS_CLIPCHILDREN, 0, 0, rect.right, rect.bottom,
    parent, nullptr, Module(), viewer);
  if (!window) return nullptr;
  try {
    viewer->Initialize();
    viewer->Open(file);
  }
  catch (const std::exception&) {
    DestroyWindow(window);
    return nullptr;
  }
  // Quick View keeps the focus on the file list.
  if (!quick) viewer->Focus();
  return window;
}

// tag.dll is delay-loaded; this is where its functions come from.
FARPROC WINAPI DelayLoad(unsigned event, PDelayLoadInfo info)
{
  if (event == dliNotePreLoadLibrary && _stricmp(info->szDll, "tag.dll") == 0) return reinterpret_cast<FARPROC>(tagLibrary);
  return nullptr;
}

} // namespace

} // namespace wplayer

extern "C" const PfnDliHook __pfnDliNotifyHook2 = wplayer::DelayLoad;

// ===================== Exports =======================

using namespace wplayer;

extern "C" {

HWND __stdcall ListLoadW(HWND parentWin, WCHAR* fileToLoad, int showFlags)
{
  try {
    return fileToLoad ? Load(parentWin, fileToLoad, showFlags) : nullptr;
  }
  catch (...) {
    return nullptr;
  }
}

HWND __stdcall ListLoad(HWND parentWin, char* fileToLoad, int showFlags)
{
  try {
    return fileToLoad ? Load(parentWin, FromAnsi(fileToLoad), showFlags) : nullptr;
  }
  catch (...) {
    return nullptr;
  }
}

// Another file in the same window: N / P with several files selected, or the
// cursor moving in Quick View.
int __stdcall ListLoadNextW(HWND, HWND pluginWin, WCHAR* fileToLoad, int showFlags)
{
  try {
    Viewer* viewer = Viewer::From(pluginWin);
    if (!viewer || !fileToLoad) return LISTPLUGIN_ERROR;
    const std::wstring file = fileToLoad;
    if (!Playable(file)) return LISTPLUGIN_ERROR;
    viewer->SetFlags(showFlags);
    viewer->Open(file);
    return LISTPLUGIN_OK;
  }
  catch (...) {
    return LISTPLUGIN_ERROR;
  }
}

int __stdcall ListLoadNext(HWND parentWin, HWND pluginWin, char* fileToLoad, int showFlags)
{
  try {
    if (!fileToLoad) return LISTPLUGIN_ERROR;
    std::wstring file = FromAnsi(fileToLoad);
    return ListLoadNextW(parentWin, pluginWin, file.data(), showFlags);
  }
  catch (...) {
    return LISTPLUGIN_ERROR;
  }
}

void __stdcall ListCloseWindow(HWND listWin)
{
  if (Viewer::From(listWin)) DestroyWindow(listWin);
}

void __stdcall ListGetDetectString(char* detectString, int maxlen)
{
  try {
    if (detectString && maxlen > 0) strncpy_s(detectString, static_cast<size_t>(maxlen), DetectString().c_str(), _TRUNCATE);
  }
  catch (...) {
    detectString[0] = '\0';
  }
}

int __stdcall ListSendCommand(HWND listWin, int command, int parameter)
{
  try {
    Viewer* viewer = Viewer::From(listWin);
    if (!viewer || command != lc_newparams) return LISTPLUGIN_ERROR;
    viewer->SetFlags(parameter);
    return LISTPLUGIN_OK;
  }
  catch (...) {
    return LISTPLUGIN_ERROR;
  }
}

struct ListDefaultParamStruct {
  int size;
  DWORD PluginInterfaceVersionLow;
  DWORD PluginInterfaceVersionHi;
  char DefaultIniName[MAX_PATH];
};

void __stdcall ListSetDefaultParams(ListDefaultParamStruct* dps)
{
  try {
    if (dps && dps->size >= static_cast<int>(sizeof(ListDefaultParamStruct))) iniPath = FromAnsi(dps->DefaultIniName);
  }
  catch (...) {
    // The volume is then kept for the session only.
  }
}

} // extern "C"
