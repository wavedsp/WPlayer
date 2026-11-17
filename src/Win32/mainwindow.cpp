/************************************************************************
 *
 *  WPlayer - Main window
 *
 *  FILE:      mainwindow.cpp
 *
 *  PURPOSE:   Window creation, the three-pane layout with its dividers,
 *             menus and shortcuts, playlists, the file table commands,
 *             playback, artwork and lyrics loading, window layout
 *             persistence and closing. File editing is in
 *             mainediting.cpp.
 *
 *  Update:    2026.11 Native Win32 port (2.0.0)
 *
 ************************************************************************/

#include "mainwindow.h"

#include "about.h"
#include "artwork.h"
#include "dialogs.h"
#include "importer.h"
#include "reordering.h"
#include "resource.h"
#include "theme.h"
#include "winsap.h"

#include <shellapi.h>
#include <windowsx.h>
#include <wtsapi32.h>
#include <wincodec.h>

// shellapi.h maps FindExecutable to the Shell function.
#undef FindExecutable

#include <algorithm>
#include <cmath>
#include <cwchar>

namespace wplayer {

namespace {

const wchar_t* const WindowClass = L"WPlayerMainWindow";
constexpr UINT_PTR PositionTimer = 1;
constexpr UINT_PTR SettingsTimer = 2;
constexpr UINT_PTR StatusTimer = 3;
constexpr UINT StatusNoticeMilliseconds = 6000;

// MainWindow.xaml: Width 1180, Height 780, MinWidth 900, MinHeight 620,
// the Grid margin 8, the 7 DIP splitter cells and the row and column minimums.
constexpr float DefaultWidth = 1180;
constexpr float DefaultHeight = 780;
constexpr float MinWidth = 900;
constexpr float MinHeight = 620;
constexpr float Margin = 8;
constexpr float Splitter = 7;
constexpr float PlaylistMinimum = 170;
constexpr float PlaylistMaximum = 440;
constexpr float FileColumnMinimum = 680;
constexpr float FileRowMinimum = 170;

enum CommandId : UINT {
  SwallowKey = 1,
  MenuKeyboardKey,
  MenuEscapeKey,
  MnemonicKey,
  NewPlaylistCommand = 100,
  AddFilesCommand,
  LibraryFolderCommand,
  ExitCommand,
  PlayPauseCommand,
  StopCommand,
  PreviousCommand,
  NextCommand,
  SettingsCommand,
  AppearanceCommand,
  LyricsCommand,
  AboutCommand,
  PlayCommand,
  WinsapCommand,
  ExplorerCommand,
  EditCommand,
  FetchCommand,
  MoveUpCommand,
  MoveDownCommand,
  RemoveCommand,
  DetectFormatsCommand,
  HelpCommand,
};

struct ModeChoice {
  PlaybackMode mode;
  const wchar_t* label;
  const wchar_t* description;
};

const ModeChoice ModeChoices[] = {
  { PlaybackMode::SingleFile, L"One file only", L"Play the current file once, then stop." },
  { PlaybackMode::InOrder, L"In order", L"Play the playlist in sequence, stopping after its last file." },
  { PlaybackMode::ListLoop, L"List loop", L"Play the playlist in sequence, then repeat it." },
  { PlaybackMode::Shuffle, L"Shuffle", L"Play every file once per shuffled cycle, then reshuffle." },
  { PlaybackMode::Random, L"Random", L"Make a fresh random choice each time; files can repeat before all have played." },
  { PlaybackMode::RepeatOne, L"One file loop", L"Repeat the current file until stopped." },
};

const ModeChoice& ChoiceFor(PlaybackMode mode)
{
  for (const ModeChoice& choice : ModeChoices) {
    if (choice.mode == mode) return choice;
  }
  return ModeChoices[1];
}

// Resumes the awaiting coroutine once PlaybackService reports the open as
// finished (or superseded); the resume is posted so it never runs inside
// the service's own callback.
struct Opening {
  PlaybackService& playback;
  TrackPtr track;
  const PlayerSettings& settings;
  bool autoPlay;
  bool await_ready() const noexcept { return false; }
  void await_suspend(std::coroutine_handle<> coroutine)
  {
    playback.Open(track, settings, autoPlay, [coroutine] { Async::Post([coroutine] { coroutine.resume(); }); });
  }
  void await_resume() const noexcept {}
};

// .NET's "0.##".
std::wstring Megabytes(long long bytes)
{
  wchar_t buffer[64]{};
  swprintf_s(buffer, L"%.2f", static_cast<double>(bytes) / 1024.0 / 1024.0);
  std::wstring text = buffer;
  while (!text.empty() && text.back() == L'0') text.pop_back();
  if (!text.empty() && text.back() == L'.') text.pop_back();
  return text;
}

std::wstring Percent(double value)
{
  return std::to_wstring(std::lround(value * 100)) + L"%";
}

std::wstring Join(const std::vector<std::wstring>& parts, const wchar_t* separator)
{
  std::wstring text;
  for (const std::wstring& part : parts) {
    if (part.empty()) continue;
    if (!text.empty()) text += separator;
    text += part;
  }
  return text;
}

bool IsBlank(const std::wstring& text)
{
  return Trim(text).empty();
}

std::wstring RawText(const PlayerSettings& settings)
{
  return L"Raw " + std::to_wstring(settings.rawSampleRate) + L" Hz | " + (settings.rawChannels == 2 ? L"Stereo" : L"Mono") + L" | " +
    std::to_wstring(settings.rawBitsPerSample) + L"-bit";
}

bool IsCancellation(std::exception_ptr failure)
{
  try {
    std::rethrow_exception(failure);
  }
  catch (const Cancelled&) {
    return true;
  }
  catch (...) {
    return false;
  }
}

void Repaint(HWND window)
{
  if (window) RedrawWindow(window, nullptr, nullptr, RDW_INVALIDATE | RDW_ALLCHILDREN);
}

} // namespace

// ===================== Creation =======================

MainWindow::MainWindow(LibraryStore& libraryStore) : store(libraryStore)
{
}

MainWindow::~MainWindow()
{
  playback.reset();
}

/*****************************************************************************
 * MainWindow::LoadLibraryData
 *
 * 1.x's constructor: settings, then the playlists in their saved order,
 * marking missing files and re-reading raw files under the current raw
 * format. Only existence and raw sizes are read; tags and artwork wait
 * until a file is selected, so the first paint is not held up.
 *
 *****************************************************************************/
void MainWindow::LoadLibraryData()
{
  settings = store.LoadSettings();
  ResolveFormats();
  Theme::Apply(settings.theme, settings.accent);
  playlists = store.LoadPlaylists(&settings.playlistOrder);
  for (const PlaylistPtr& playlist : playlists) {
    for (const TrackPtr& track : playlist->tracks) {
      const bool exists = FileExists(track->filePath);
      if (!exists) track->issue = L"File not found. Remove it from the playlist or restore the original file.";
      else if (track->IsRaw()) RefreshRaw(*track);
    }
  }
}

void MainWindow::Create()
{
  LoadLibraryData();
  wchar_t capture[MAX_PATH]{};
  const DWORD captureLength = GetEnvironmentVariableW(L"WPLAYER_CAPTURE_PATH", capture, MAX_PATH);
  if (captureLength > 0 && captureLength < MAX_PATH) capturePath = capture;
  if (!capturePath.empty()) captureMessage = RegisterWindowMessageW(L"WPlayer.Capture");
  const HINSTANCE instance = GetModuleHandleW(nullptr);
  WNDCLASSEXW windowClass{ sizeof(windowClass) };
  windowClass.lpfnWndProc = &Procedure;
  windowClass.hInstance = instance;
  windowClass.hIcon = LoadIconW(instance, MAKEINTRESOURCEW(IDI_WPLAYER));
  windowClass.hIconSm = static_cast<HICON>(LoadImageW(instance, MAKEINTRESOURCEW(IDI_WPLAYER), IMAGE_ICON,
    GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), LR_DEFAULTCOLOR));
  windowClass.hCursor = LoadCursorW(nullptr, IDC_ARROW);
  windowClass.lpszClassName = WindowClass;
  RegisterClassExW(&windowClass);

  hwnd = CreateWindowExW(0, WindowClass, L"WPlayer", WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN, CW_USEDEFAULT, CW_USEDEFAULT,
    CW_USEDEFAULT, CW_USEDEFAULT, nullptr, nullptr, instance, this);
  if (!hwnd) throw AppError(L"The main window could not be created: " + SystemMessage(GetLastError()));
  // WM_GETICON only reports icons set through WM_SETICON; shell tools and the installer test query it.
  SendMessageW(hwnd, WM_SETICON, ICON_BIG, reinterpret_cast<LPARAM>(windowClass.hIcon));
  SendMessageW(hwnd, WM_SETICON, ICON_SMALL, reinterpret_cast<LPARAM>(windowClass.hIconSm));
  Theme::StyleWindow(hwnd);
  WTSRegisterSessionNotification(hwnd, NOTIFY_FOR_THIS_SESSION);
  Async::SetDispatchWindow(hwnd);

  menu.Create(hwnd, { L"&File", L"&Playback", L"&Options", L"&Help" });
  playlistPanel.Create(hwnd);
  fileHeader.Create(hwnd);
  std::vector<TableColumn> columns{
    { .key = ColumnKey::Sequence, .header = L"#", .width = 44, .sortable = false },
    { .key = ColumnKey::FileName, .header = L"File name", .star = 2, .minimum = 155 },
    { .key = ColumnKey::Title, .header = L"Title", .star = 1, .minimum = 100 },
    { .key = ColumnKey::Artist, .header = L"Artist", .star = 1, .minimum = 90 },
    { .key = ColumnKey::Duration, .header = L"Length", .width = 75 },
    { .key = ColumnKey::Album, .header = L"Album", .star = 1, .minimum = 90 },
    { .key = ColumnKey::Format, .header = L"Type", .width = 62 },
    { .key = ColumnKey::Remove, .header = L"", .width = 44, .sortable = false },
  };
  table.Create(hwnd, std::move(columns), true);
  table.SetEmptyText(L"Drop audio files here or use + to add files.\nDouble-click a row to play.");
  details.Create(hwnd);
  controls.Create(hwnd);
  status.Create(hwnd);

  playback = std::make_unique<PlaybackService>();
  Wire();

  playback->SetVolume(settings.volume);
  controls.volume->value = settings.volume;
  controls.SetVolumeText(Percent(settings.volume));
  controls.mute->glyph = settings.volume == 0 ? 0xE74F : 0xE767;
  const ModeChoice& mode = ChoiceFor(settings.mode);
  controls.mode->text = mode.label;
  controls.mode->tooltip = mode.description;
  controls.info->glyph = settings.infoExpanded ? 0xE70D : 0xE70E;
  controls.info->tooltip = settings.infoExpanded ? L"Hide file information" : L"Show file information";
  details.lyrics.SetDocument(&currentLyrics);
  status.SetRaw(RawText(settings));
  playlistPanel.list.SetPlaylists(playlists);
  RefreshLibrarySummary();
  RestoreWindowLayout();
  Layout();

  ready = true;
  PlaylistPtr initial;
  for (const PlaylistPtr& playlist : playlists) {
    if (settings.lastPlayedPlaylist && playlist->id == *settings.lastPlayedPlaylist) initial = playlist;
  }
  for (const PlaylistPtr& playlist : playlists) {
    if (!initial && settings.selectedPlaylist && playlist->id == *settings.selectedPlaylist) initial = playlist;
  }
  if (!initial && !playlists.empty()) initial = playlists.front();
  SelectPlaylist(initial);
  UpdatePlayback();

  ShowWindow(hwnd, startMaximized ? SW_SHOWMAXIMIZED : SW_SHOWNORMAL);
  UpdateWindow(hwnd);
  SetTimer(hwnd, PositionTimer, 200, nullptr);
  SetFocus(table.Handle());
  if (selectedTrack) table.ScrollIntoView(selectedTrack);
  const bool initialized = playback->IsInitialized();
  if (initialized) Async::Post([this] { ShowStartupNotes(); });
  else playback->onInitialized = [this] { Async::Post([this] { ShowStartupNotes(); }); };
}

// 1.x Window.Loaded, after the audio engine has initialized.
void MainWindow::ShowStartupNotes()
{
  if (closing) return;
  const std::optional<std::wstring>& error = playback->InitializationError();
  if (error) SetStatus(L"Audio initialization failed: " + *error);
  if (store.Warnings().empty()) return;
  std::wstring text = L"Some library files could not be loaded. They have not been deleted.";
  for (const std::wstring& warning : store.Warnings()) text += L"\n\n" + warning;
  MessageBoxW(hwnd, text.c_str(), L"WPlayer library warnings", MB_OK | MB_ICONWARNING);
}

/*****************************************************************************
 * MainWindow::Wire
 *
 * Connects the painted controls and the playback service to the 1.x
 * event handlers.
 *
 *****************************************************************************/
void MainWindow::Wire()
{
  menu.onBuild = [this](int index) { return BuildMenu(index); };
  menu.onCommand = [this](UINT id) { Command(id); };
  playlistPanel.add->onClick = [this] { NewPlaylist(); };
  playlistPanel.list.onSelect = [this](const PlaylistPtr& playlist) { SelectPlaylist(playlist); };
  playlistPanel.list.onOptions = [this](const PlaylistPtr& playlist, POINT screen) { ShowPlaylistOptions(playlist, screen); };
  playlistPanel.list.onReorder = [this](const std::vector<PlaylistPtr>& moving, int insertion) { ReorderPlaylists(moving, insertion); };
  fileHeader.add->onClick = [this] { AddFiles(); };
  fileHeader.edit->onClick = [this] { EditSelectedFiles(); };
  fileHeader.fetch->onClick = [this] { FetchPlaylist(); };
  table.onSelectionChanged = [this] {
    SetSelectedTrack(table.Primary());
    RefreshInfo();
    RefreshFileCommands();
  };
  table.onActivate = [this](const TrackPtr& track) { StartOperation(Play(track, selectedPlaylist)); };
  table.onRemove = [this](const TrackPtr& track) { RemoveTracks({ track }); };
  table.onContextMenu = [this](POINT screen, const TrackPtr& row) { ShowFileMenu(screen, row); };
  table.onReorder = [this](const std::vector<TrackPtr>& moving, int insertion) { ReorderTracks(moving, insertion); };
  table.onDropFiles = [this](std::vector<std::wstring> paths) { StartOperation(AddPaths(std::move(paths))); };
  status.raw->onClick = [this] { StartOperation(EditSettings()); };

  controls.onNowPlaying = [this] { ShowPlayingTrack(); };
  controls.info->onClick = [this] { ToggleInfo(); };
  controls.previous->onClick = [this] { StartOperation(Advance(true)); };
  controls.back->onClick = [this] { playback->Seek(playback->Position() - 5); };
  controls.stop->onClick = [this] { playback->Stop(); };
  controls.play->onClick = [this] { StartOperation(PlayPause()); };
  controls.forward->onClick = [this] { playback->Seek(playback->Position() + 5); };
  controls.next->onClick = [this] { StartOperation(Advance()); };
  controls.mute->onClick = [this] { ToggleMute(); };
  controls.volume->onChange = [this](double value) { SetVolume(value); };
  controls.volume->onWheel = [this](int delta) { SetVolume(std::clamp(controls.volume->value + 0.05 * delta, 0.0, 1.0)); };
  controls.mode->onClick = [this] { ShowModeMenu(); };
  controls.position->onChange = [this](double value) {
    if (!ready) return;
    controls.SetTime(TimeText(value) + L" / " + TimeText(playback->Duration()));
    if (controls.position->dragging) seeking = true;
    else playback->Seek(value);
  };
  controls.position->onRelease = [this] { FinishSeek(); };

  playback->onChanged = [this] {
    RememberPlayingPosition();
    SaveSoon();
    UpdatePlayback();
  };
  playback->onWarning = [this](const std::wstring& message) { SetStatus(message); };
  playback->onEnded = [this] {
    if (editingFiles) advanceAfterEdit = true;
    else if (!closing) StartOperation(Advance(false, true));
  };
  playback->onFailed = [this](const std::wstring& message) {
    // Posted: a modal box inside the service's poll would re-enter it.
    Async::Post([this, message] {
      if (closing) return;
      SetStatus(L"Playback failed");
      MessageBoxW(hwnd, message.c_str(), L"Playback error", MB_OK | MB_ICONERROR);
    });
  };
}

// ===================== Layout =======================

float MainWindow::Scale() const
{
  return GetDpiForWindow(hwnd) / 96.0f;
}

int MainWindow::Px(float dip) const
{
  return static_cast<int>(std::lround(dip * Scale()));
}

float MainWindow::PlaylistWidth(float panelsWidth) const
{
  const float maximum = std::max(PlaylistMinimum, std::min(PlaylistMaximum, panelsWidth - Splitter - FileColumnMinimum));
  return std::clamp(static_cast<float>(playlistWidth), PlaylistMinimum, maximum);
}

bool MainWindow::LyricsBeside() const
{
  // The details panel sits inside the information border's frame.
  const float panelWidth = (infoBorder.right - infoBorder.left - 2 * borderPixels) / Scale();
  return panelWidth + 0.001f >= DetailsPanel::BesideMinimumWidth;
}

float MainWindow::InfoMinimum(bool beside) const
{
  if (!settings.infoExpanded) return 0;
  const bool lyricsVisible = !currentLyrics.lines.empty() && settings.showLyrics;
  return lyricsVisible && !beside ? 400.0f : 270.0f;
}

/*****************************************************************************
 * MainWindow::MinimumTrackSize
 *
 * 1.x UpdatePanelLayout: the minimum grows with the playlist column and
 * with the information row's minimum, which depends on where the lyrics
 * sit. WPF's MinWidth/MinHeight include the frame, as ptMinTrackSize does.
 *
 *****************************************************************************/
SIZE MainWindow::MinimumTrackSize() const
{
  const UINT dpi = GetDpiForWindow(hwnd);
  const float s = dpi / 96.0f;
  RECT frame{};
  AdjustWindowRectExForDpi(&frame, static_cast<DWORD>(GetWindowLongPtrW(hwnd, GWL_STYLE)), FALSE,
    static_cast<DWORD>(GetWindowLongPtrW(hwnd, GWL_EXSTYLE)), dpi);
  const float frameWidth = (frame.right - frame.left) / s;
  const float frameHeight = (frame.bottom - frame.top) / s;
  RECT client{};
  GetClientRect(hwnd, &client);
  const float playlist = PlaylistWidth(client.right / s - 2 * Margin);
  const float width = std::max(MinWidth, std::ceil(playlist + Splitter + FileColumnMinimum + 2 * Margin + frameWidth));
  const float divider = settings.infoExpanded ? Splitter : 0;
  const float chromeHeight = MenuBar::BarHeight + StatusBar::Height + 2 * Margin + frameHeight;
  const float height = std::max(MinHeight, std::ceil(FileRowMinimum + divider + InfoMinimum(LyricsBeside()) + chromeHeight));
  return { static_cast<LONG>(std::lround(width * s)), static_cast<LONG>(std::lround(height * s)) };
}

/*****************************************************************************
 * MainWindow::Layout
 *
 * MainWindow.xaml's DockPanel: menu on top, status bar at the bottom and
 * the panels grid between with an 8 DIP margin. The playlist column is
 * beside the file column; the file column stacks the file panel, the
 * 7 DIP divider row and the information panel, which folds to just its
 * playback controls.
 *
 *****************************************************************************/
void MainWindow::Layout()
{
  RECT client{};
  GetClientRect(hwnd, &client);
  if (client.right <= 0 || client.bottom <= 0) return;
  const float s = Scale();
  borderPixels = std::max(1, static_cast<int>(std::lround(s)));
  const int b = borderPixels;
  const float w = client.right / s;
  const float h = client.bottom / s;
  const int menuBottom = Px(MenuBar::BarHeight);
  const int statusTop = Px(h - StatusBar::Height);
  menu.Place(0, 0, client.right, menuBottom);
  status.Place(0, statusTop, client.right, client.bottom - statusTop);

  const float left = Margin;
  const float top = MenuBar::BarHeight + Margin;
  const float right = std::max(left, w - Margin);
  const float bottom = std::max(top, h - StatusBar::Height - Margin);
  const float playlist = PlaylistWidth(right - left);
  playlistBorder = { Px(left), Px(top), Px(left + playlist), Px(bottom) };
  columnDivider = { Px(left + playlist), Px(top), Px(left + playlist + Splitter), Px(bottom) };
  const float columnLeft = left + playlist + Splitter;
  infoBorder.left = Px(columnLeft);
  infoBorder.right = Px(right);
  const bool beside = LyricsBeside();
  const bool lyricsVisible = !currentLyrics.lines.empty() && settings.showLyrics;
  details.SetArrangement(beside, lyricsVisible);

  float fileBottom = 0;
  if (settings.infoExpanded) {
    const float available = bottom - top - Splitter;
    const float highest = std::max(FileRowMinimum, available - InfoMinimum(beside));
    const float fileHeight = std::clamp(static_cast<float>(available * fileFraction), FileRowMinimum, highest);
    fileBottom = top + fileHeight;
    rowDivider = { Px(columnLeft), Px(fileBottom), Px(right), Px(fileBottom + Splitter) };
    infoBorder.top = rowDivider.bottom;
  }
  else {
    const float infoHeight = ControlsPanel::Height + 2.0f * b / s;
    fileBottom = std::max(top + FileRowMinimum, bottom - infoHeight - Splitter);
    rowDivider = {};
    infoBorder.top = Px(fileBottom + Splitter);
  }
  infoBorder.bottom = Px(bottom);
  fileBorder = { Px(columnLeft), Px(top), Px(right), Px(fileBottom) };

  auto inside = [b](const RECT& r) { return RECT{ r.left + b, r.top + b, r.right - b, r.bottom - b }; };
  const RECT playlistArea = inside(playlistBorder);
  playlistPanel.Place(playlistArea.left, playlistArea.top, playlistArea.right - playlistArea.left, playlistArea.bottom - playlistArea.top);
  const RECT fileArea = inside(fileBorder);
  const int headerBottom = std::min(static_cast<int>(fileArea.bottom), static_cast<int>(fileArea.top) + Px(FileHeader::Height));
  fileHeader.Place(fileArea.left, fileArea.top, fileArea.right - fileArea.left, headerBottom - fileArea.top);
  table.Place(fileArea.left, headerBottom, fileArea.right - fileArea.left, std::max(0, static_cast<int>(fileArea.bottom) - headerBottom));
  const RECT infoArea = inside(infoBorder);
  const int controlsTop = std::max(static_cast<int>(infoArea.top), static_cast<int>(infoArea.bottom) - Px(ControlsPanel::Height));
  controls.Place(infoArea.left, controlsTop, infoArea.right - infoArea.left, infoArea.bottom - controlsTop);
  details.Place(infoArea.left, infoArea.top, infoArea.right - infoArea.left, std::max(0, controlsTop - static_cast<int>(infoArea.top)));
  ShowWindow(details.Handle(), settings.infoExpanded ? SW_SHOWNA : SW_HIDE);
  InvalidateRect(hwnd, nullptr, FALSE);
}

// 1.x UpdatePanelLayout: re-place the lyrics, and let a grown minimum
// enlarge the window as WPF does when MinWidth/MinHeight rise.
void MainWindow::UpdatePanelLayout()
{
  if (!hwnd) return;
  Layout();
  const bool resizable = IsWindowVisible(hwnd) && !IsZoomed(hwnd) && !IsIconic(hwnd);
  if (!resizable) return;
  RECT bounds{};
  GetWindowRect(hwnd, &bounds);
  const SIZE minimum = MinimumTrackSize();
  const LONG width = std::max(bounds.right - bounds.left, minimum.cx);
  const LONG height = std::max(bounds.bottom - bounds.top, minimum.cy);
  const bool grow = width != bounds.right - bounds.left || height != bounds.bottom - bounds.top;
  if (grow) SetWindowPos(hwnd, nullptr, 0, 0, width, height, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
}

void MainWindow::PaintBackground(HDC dc, const RECT& area)
{
  const Palette& p = Theme::Current();
  const HBRUSH background = CreateSolidBrush(p.windowBackground.ToColorRef());
  FillRect(dc, &area, background);
  DeleteObject(background);
  const HBRUSH border = CreateSolidBrush(p.panelBorder.ToColorRef());
  const int b = borderPixels;
  for (const RECT* panel : { &playlistBorder, &fileBorder, &infoBorder }) {
    const RECT& r = *panel;
    const RECT edges[4] = { { r.left, r.top, r.right, r.top + b }, { r.left, r.bottom - b, r.right, r.bottom },
      { r.left, r.top, r.left + b, r.bottom }, { r.right - b, r.top, r.right, r.bottom } };
    for (const RECT& edge : edges) FillRect(dc, &edge, border);
  }
  DeleteObject(border);
}

void MainWindow::DragColumn(int x)
{
  const float s = Scale();
  RECT client{};
  GetClientRect(hwnd, &client);
  playlistWidth = x / s - dragGrab - Margin;
  playlistWidth = PlaylistWidth(client.right / s - 2 * Margin);
  Layout();
}

void MainWindow::DragRow(int y)
{
  const float s = Scale();
  RECT client{};
  GetClientRect(hwnd, &client);
  const float top = MenuBar::BarHeight + Margin;
  const float available = client.bottom / s - StatusBar::Height - Margin - top - Splitter;
  if (available <= 0) return;
  const float highest = std::max(FileRowMinimum, available - InfoMinimum(LyricsBeside()));
  const float fileHeight = std::clamp(y / s - dragGrab - top, FileRowMinimum, highest);
  fileFraction = std::clamp(static_cast<double>(fileHeight / available), 0.05, 0.95);
  Layout();
}

double MainWindow::CurrentFileFraction() const
{
  return fileFraction;
}

// ===================== Window procedure =======================

LRESULT CALLBACK MainWindow::Procedure(HWND window, UINT message, WPARAM wParam, LPARAM lParam)
{
  if (message == WM_NCCREATE) {
    const auto* create = reinterpret_cast<const CREATESTRUCTW*>(lParam);
    SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(create->lpCreateParams));
    reinterpret_cast<MainWindow*>(create->lpCreateParams)->hwnd = window;
  }
  auto* self = reinterpret_cast<MainWindow*>(GetWindowLongPtrW(window, GWLP_USERDATA));
  if (!self) return DefWindowProcW(window, message, wParam, lParam);
  return self->Dispatch(message, wParam, lParam);
}

LRESULT MainWindow::Dispatch(UINT message, WPARAM wParam, LPARAM lParam)
{
  if (captureMessage && message == captureMessage) {
    return CaptureClient();
  }
  switch (message) {
  case Async::RunMessage:
    Async::Run(lParam);
    return 0;
  case WM_SIZE:
    if (wParam != SIZE_MINIMIZED && menu.Handle()) Layout();
    return 0;
  case WM_ERASEBKGND:
    return 1;
  case WM_PAINT: {
    PAINTSTRUCT ps;
    const HDC dc = BeginPaint(hwnd, &ps);
    PaintBackground(dc, ps.rcPaint);
    EndPaint(hwnd, &ps);
    return 0;
  }
  case WM_PRINTCLIENT: {
    RECT client{};
    GetClientRect(hwnd, &client);
    PaintBackground(reinterpret_cast<HDC>(wParam), client);
    return 0;
  }
  case WM_GETMINMAXINFO: {
    if (!menu.Handle()) break;
    auto* info = reinterpret_cast<MINMAXINFO*>(lParam);
    const SIZE minimum = MinimumTrackSize();
    info->ptMinTrackSize = { minimum.cx, minimum.cy };
    return 0;
  }
  case WM_DPICHANGED: {
    const RECT* suggested = reinterpret_cast<const RECT*>(lParam);
    SetWindowPos(hwnd, nullptr, suggested->left, suggested->top, suggested->right - suggested->left,
      suggested->bottom - suggested->top, SWP_NOZORDER | SWP_NOACTIVATE);
    Layout();
    return 0;
  }
  case WM_SETCURSOR: {
    POINT point{};
    GetCursorPos(&point);
    ScreenToClient(hwnd, &point);
    const bool client = LOWORD(lParam) == HTCLIENT;
    const bool overColumn = (client && PtInRect(&columnDivider, point)) || dragging == Drag::Column;
    const bool overRow = (client && PtInRect(&rowDivider, point)) || dragging == Drag::Row;
    if (overColumn || overRow) {
      SetCursor(LoadCursorW(nullptr, overColumn ? IDC_SIZEWE : IDC_SIZENS));
      return TRUE;
    }
    break;
  }
  case WM_LBUTTONDOWN: {
    const POINT point{ GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) };
    const bool column = PtInRect(&columnDivider, point) != FALSE;
    const bool row = PtInRect(&rowDivider, point) != FALSE;
    if (!column && !row) break;
    dragging = column ? Drag::Column : Drag::Row;
    dragGrab = column ? (point.x - columnDivider.left) / Scale() : (point.y - rowDivider.top) / Scale();
    SetCapture(hwnd);
    return 0;
  }
  case WM_MOUSEMOVE:
    if (dragging == Drag::Column) DragColumn(GET_X_LPARAM(lParam));
    if (dragging == Drag::Row) DragRow(GET_Y_LPARAM(lParam));
    return 0;
  case WM_LBUTTONUP:
    if (dragging != Drag::None) {
      ReleaseCapture();
      SaveSoon();
    }
    return 0;
  case WM_CAPTURECHANGED:
    dragging = Drag::None;
    return 0;
  case WM_TIMER:
    if (wParam == PositionTimer) UpdatePosition();
    if (wParam == SettingsTimer) {
      KillTimer(hwnd, SettingsTimer);
      SaveSettingsNow();
    }
    if (wParam == StatusTimer) ShowRestingStatus();
    return 0;
  case WM_ACTIVATE:
    if (LOWORD(wParam) == WA_INACTIVE) {
      const HWND focus = GetFocus();
      if (focus && IsChild(hwnd, focus)) lastFocus = focus;
    }
    break;
  case WM_SETFOCUS: {
    const bool remembered = lastFocus && IsWindow(lastFocus) && IsChild(hwnd, lastFocus);
    const HWND target = remembered ? lastFocus : table.Handle();
    if (target) SetFocus(target);
    return 0;
  }
  case WM_SETTINGCHANGE: {
    const bool colours = lParam && lstrcmpiW(reinterpret_cast<const wchar_t*>(lParam), L"ImmersiveColorSet") == 0;
    if (colours && settings.theme == AppTheme::System) ApplyTheme();
    break;
  }
  case WM_INITMENU:
    // The title-bar system menu opens through DefWindowProc, not Theme::TrackMenu.
    Theme::ReassertMenuMode();
    break;
  case WM_WTSSESSION_CHANGE:
    // Direct2D targets can be lost while the session is locked.
    if (wParam == WTS_SESSION_UNLOCK || wParam == WTS_CONSOLE_CONNECT || wParam == WTS_REMOTE_CONNECT) Repaint(hwnd);
    return 0;
  case WM_DISPLAYCHANGE:
    Repaint(hwnd);
    break;
  case WM_POWERBROADCAST:
    if (wParam == PBT_APMRESUMEAUTOMATIC) Repaint(hwnd);
    break;
  case WM_CLOSE:
    Close();
    return 0;
  case WM_DESTROY:
    WTSUnRegisterSessionNotification(hwnd);
    KillTimer(hwnd, PositionTimer);
    KillTimer(hwnd, SettingsTimer);
    KillTimer(hwnd, StatusTimer);
    Async::SetDispatchWindow(nullptr);
    PostQuitMessage(0);
    return 0;
  }
  return DefWindowProcW(hwnd, message, wParam, lParam);
}

// ===================== Keyboard =======================

/*****************************************************************************
 * MainWindow::KeyFor
 *
 * Decides, before TranslateMessage, whether a key of this window or one of
 * its painted children is a window-wide shortcut (1.x Window_KeyDown) or
 * belongs to the menu bar: Alt alone and F10 enter its keyboard mode,
 * Alt+letter opens a menu by its access key. Dialogs are other top-level
 * windows and keep their keys.
 *
 *****************************************************************************/
std::optional<KeyCommand> MainWindow::KeyFor(const MSG& message) const
{
  const bool key = message.message >= WM_KEYFIRST && message.message <= WM_KEYLAST;
  if (!key || !hwnd || closing || GetAncestor(message.hwnd, GA_ROOT) != hwnd) return std::nullopt;
  const bool menuKeyboard = menu.KeyboardMode() && GetFocus() == menu.Handle();
  const UINT vk = static_cast<UINT>(message.wParam);
  switch (message.message) {
  case WM_SYSKEYDOWN:
    if (vk == VK_MENU) return KeyCommand{ SwallowKey };
    if (vk == VK_F10) return KeyCommand{ MenuKeyboardKey };
    return std::nullopt;
  case WM_SYSKEYUP: {
    if (vk != VK_MENU && vk != VK_F10) return std::nullopt;
    const bool toggle = vk == VK_MENU && altAlone;
    if (toggle && menuKeyboard) return KeyCommand{ MenuEscapeKey };
    if (toggle) return KeyCommand{ MenuKeyboardKey };
    return KeyCommand{ SwallowKey };
  }
  case WM_SYSCHAR: {
    if (message.wParam == L' ') return std::nullopt;
    const int index = menu.MnemonicIndex(static_cast<wchar_t>(message.wParam));
    if (index < 0) return std::nullopt;
    return KeyCommand{ MnemonicKey, index };
  }
  case WM_KEYDOWN: {
    if (menuKeyboard) return std::nullopt;
    const bool control = GetKeyState(VK_CONTROL) < 0;
    const bool shift = GetKeyState(VK_SHIFT) < 0;
    const bool alt = GetKeyState(VK_MENU) < 0;
    if (control && !shift && !alt) {
      if (vk == 'N') return KeyCommand{ NewPlaylistCommand };
      if (vk == 'O') return KeyCommand{ AddFilesCommand };
      if (vk == VK_LEFT) return KeyCommand{ PreviousCommand };
      if (vk == VK_RIGHT) return KeyCommand{ NextCommand };
      return std::nullopt;
    }
    if (control || shift || alt) return std::nullopt;
    if (vk == VK_F1) return KeyCommand{ HelpCommand };
    if (vk == VK_SPACE) return KeyCommand{ PlayPauseCommand };
    if (vk == VK_DELETE && GetFocus() == table.Handle()) return KeyCommand{ RemoveCommand };
    return std::nullopt;
  }
  }
  return std::nullopt;
}

// Alt pressed and released with nothing in between toggles the menu bar.
void MainWindow::ObserveKey(const MSG& message)
{
  const bool key = message.message >= WM_KEYFIRST && message.message <= WM_KEYLAST;
  if (!key || !hwnd || GetAncestor(message.hwnd, GA_ROOT) != hwnd) return;
  const UINT vk = static_cast<UINT>(message.wParam);
  switch (message.message) {
  case WM_SYSKEYDOWN:
    if (vk != VK_MENU) altAlone = false;
    else if ((message.lParam & (1 << 30)) == 0) altAlone = true;
    break;
  case WM_SYSKEYUP:
    if (vk == VK_MENU || vk == VK_F10) altAlone = false;
    break;
  case WM_KEYDOWN:
    altAlone = false;
    break;
  }
}

void MainWindow::Run(const KeyCommand& key)
{
  switch (key.command) {
  case SwallowKey:
    break;
  case MenuKeyboardKey:
    menu.EnterKeyboardMode();
    break;
  case MenuEscapeKey:
    SendMessageW(menu.Handle(), WM_KEYDOWN, VK_ESCAPE, 0);
    break;
  case MnemonicKey:
    menu.OpenByIndex(key.menuIndex);
    break;
  default:
    Command(key.command);
    break;
  }
}

void MainWindow::Activate()
{
  if (!hwnd || !IsWindowVisible(hwnd)) return;
  if (IsIconic(hwnd)) ShowWindow(hwnd, SW_RESTORE);
  SetForegroundWindow(hwnd);
}

// ===================== Menus and commands =======================

HMENU MainWindow::BuildMenu(int index)
{
  HMENU popup = CreatePopupMenu();
  auto item = [popup](UINT id, const wchar_t* text, bool checked = false) {
    AppendMenuW(popup, MF_STRING | (checked ? MF_CHECKED : MF_UNCHECKED), id, text);
  };
  auto separator = [popup] { AppendMenuW(popup, MF_SEPARATOR, 0, nullptr); };
  switch (index) {
  case 0:
    item(NewPlaylistCommand, L"&New playlist...\tCtrl+N");
    item(AddFilesCommand, L"&Add files...\tCtrl+O");
    separator();
    item(LibraryFolderCommand, L"Open &library folder");
    separator();
    item(ExitCommand, L"E&xit");
    break;
  case 1:
    item(PlayPauseCommand, L"&Play / Pause\tSpace");
    item(StopCommand, L"&Stop");
    item(PreviousCommand, L"Pre&vious track\tCtrl+Left");
    item(NextCommand, L"&Next track\tCtrl+Right");
    break;
  case 2:
    item(SettingsCommand, L"&Audio and WinSap settings...");
    item(AppearanceCommand, L"A&ppearance...");
    separator();
    item(LyricsCommand, L"Show &lyrics", settings.showLyrics);
    separator();
    item(DetectFormatsCommand, L"&Detect Supported Formats");
    break;
  default:
    item(HelpCommand, L"&Help Topics\tF1");
    separator();
    item(AboutCommand, L"&About WPlayer");
    break;
  }
  return popup;
}

void MainWindow::Command(UINT id)
{
  switch (id) {
  case NewPlaylistCommand: NewPlaylist(); break;
  case AddFilesCommand: AddFiles(); break;
  case LibraryFolderCommand: OpenLibraryFolder(); break;
  case ExitCommand: Close(); break;
  case PlayPauseCommand: StartOperation(PlayPause()); break;
  case StopCommand: playback->Stop(); break;
  case PreviousCommand: StartOperation(Advance(true)); break;
  case NextCommand: StartOperation(Advance()); break;
  // 1.x opens the same settings dialog from both items.
  case SettingsCommand:
  case AppearanceCommand:
    StartOperation(EditSettings());
    break;
  case LyricsCommand: ToggleLyrics(); break;
  case DetectFormatsCommand: DetectFormats(); break;
  case HelpCommand: ShowHelpTopics(hwnd, store.Root()); break;
  case AboutCommand: ShowAbout(hwnd); break;
  case PlayCommand:
    if (selectedTrack) StartOperation(Play(selectedTrack, selectedPlaylist));
    break;
  case WinsapCommand: OpenWinsap(); break;
  case ExplorerCommand: ShowInExplorer(); break;
  case EditCommand: EditSelectedFiles(); break;
  case FetchCommand: FetchProperty(); break;
  case MoveUpCommand: MoveTrack(-1); break;
  case MoveDownCommand: MoveTrack(1); break;
  case RemoveCommand: RemoveTracks(table.Selected()); break;
  }
}

void MainWindow::ShowFileMenu(POINT screen, const TrackPtr& row)
{
  HMENU popup = CreatePopupMenu();
  auto item = [popup](UINT id, const wchar_t* text) { AppendMenuW(popup, MF_STRING, id, text); };
  item(PlayCommand, L"&Play");
  item(WinsapCommand, L"Open in &WinSap");
  item(ExplorerCommand, L"Show in &Explorer");
  item(EditCommand, L"&Edit file properties...");
  item(FetchCommand, L"&Fetch property...");
  AppendMenuW(popup, MF_SEPARATOR, 0, nullptr);
  item(MoveUpCommand, L"Move &up");
  item(MoveDownCommand, L"Move &down");
  item(RemoveCommand, L"&Remove selected from playlist");
  const UINT chosen = Theme::TrackMenu(popup, TPM_RETURNCMD | TPM_RIGHTBUTTON, screen.x, screen.y, hwnd);
  DestroyMenu(popup);
  // 1.x FileMenu_Opening: Fetch property acts on the row under the pointer.
  propertyFetchTrack = row;
  if (chosen != 0) Command(chosen);
  propertyFetchTrack = nullptr;
}

void MainWindow::ShowModeMenu()
{
  HMENU popup = CreatePopupMenu();
  for (UINT i = 0; i < std::size(ModeChoices); i++) {
    MENUITEMINFOW item{ sizeof(item) };
    item.fMask = MIIM_FTYPE | MIIM_STATE | MIIM_ID | MIIM_STRING;
    item.fType = MFT_STRING | MFT_RADIOCHECK;
    item.fState = ModeChoices[i].mode == settings.mode ? MFS_CHECKED : MFS_UNCHECKED;
    item.wID = i + 1;
    item.dwTypeData = const_cast<wchar_t*>(ModeChoices[i].label);
    InsertMenuItemW(popup, i, TRUE, &item);
  }
  const float s = controls.Scale();
  const RectF& r = controls.mode->rect;
  POINT origin{ static_cast<LONG>(r.left * s), static_cast<LONG>((r.bottom + 1) * s) };
  ClientToScreen(controls.Handle(), &origin);
  controls.mode->active = true;
  controls.Invalidate();
  const UINT chosen = Theme::TrackMenu(popup, TPM_RETURNCMD | TPM_LEFTALIGN | TPM_TOPALIGN | TPM_LEFTBUTTON, origin.x, origin.y, hwnd);
  DestroyMenu(popup);
  controls.mode->active = false;
  if (chosen >= 1 && chosen <= std::size(ModeChoices)) {
    const ModeChoice& choice = ModeChoices[chosen - 1];
    settings.mode = choice.mode;
    controls.mode->text = choice.label;
    controls.mode->tooltip = choice.description;
    SaveSoon();
  }
  controls.Invalidate();
}

void MainWindow::ToggleInfo()
{
  settings.infoExpanded = !settings.infoExpanded;
  controls.info->glyph = settings.infoExpanded ? 0xE70D : 0xE70E;
  controls.info->tooltip = settings.infoExpanded ? L"Hide file information" : L"Show file information";
  controls.Invalidate();
  UpdatePanelLayout();
  details.lyrics.CenterCurrent();
  SaveSoon();
}

void MainWindow::ToggleLyrics()
{
  settings.showLyrics = !settings.showLyrics;
  UpdatePanelLayout();
  details.lyrics.CenterCurrent();
  SaveSoon();
}

// First run and upgrades probe and save; otherwise the saved result is the gate.
void MainWindow::ResolveFormats()
{
  const bool probed = FormatProbe::Resolve(settings.formatCapabilities);
  AudioFiles::SetSupported(settings.formatCapabilities->audioExtensions);
  if (!probed) return;
  try {
    store.SaveSettings(settings);
  }
  catch (const AppError&) {
    // The result is in memory and is written by the next settings save.
  }
}

void MainWindow::DetectFormats()
{
  settings.formatCapabilities = FormatProbe::Detect();
  AudioFiles::SetSupported(settings.formatCapabilities->audioExtensions);
  SaveSettingsNow();
  const std::vector<std::wstring> supported = AudioFiles::Supported();
  auto join = [](const std::vector<std::wstring>& items) {
    std::wstring text;
    for (const std::wstring& item : items) text += (text.empty() ? L"" : L"  ") + item;
    return text;
  };
  std::vector<std::wstring> missing;
  for (const std::wstring& candidate : FormatProbe::Candidates()) {
    if (!std::binary_search(supported.begin(), supported.end(), candidate)) missing.push_back(candidate);
  }
  const size_t baseline = FormatProbe::Baseline().size();
  std::wstring text = L"WPlayer can add " + std::to_wstring(supported.size()) + L" audio file types:\n\n" + join(supported) +
    L"\n\nAlways supported: " + std::to_wstring(baseline) + L". Detected through Windows Media Foundation: " +
    std::to_wstring(supported.size() - baseline) + L".";
  if (!missing.empty()) text += L"\n\nNot available on this PC (" + std::to_wstring(missing.size()) + L"): " + join(missing);
  SetStatus(L"Supported formats detected: " + std::to_wstring(supported.size()) + L" file types");
  MessageBoxW(hwnd, text.c_str(), L"Supported formats", MB_OK | MB_ICONINFORMATION);
}

void MainWindow::ApplyTheme()
{
  Theme::Apply(settings.theme, settings.accent);
  Theme::StyleWindow(hwnd);
  menu.ThemeChanged();
  playlistPanel.ThemeChanged();
  playlistPanel.list.ThemeChanged();
  fileHeader.ThemeChanged();
  table.ThemeChanged();
  details.ThemeChanged();
  details.lyrics.ThemeChanged();
  controls.ThemeChanged();
  status.ThemeChanged();
  Repaint(hwnd);
}

// ===================== Operations =======================

void MainWindow::StartOperation(Task task)
{
  Guard(std::move(task)).Detach();
}

/*****************************************************************************
 * MainWindow::Guard
 *
 * 1.x's Safe for asynchronous handlers, plus the bookkeeping that lets
 * WM_CLOSE wait for every running operation before the window and the
 * audio engine are destroyed.
 *
 *****************************************************************************/
Task MainWindow::Guard(Task inner)
{
  liveOperations++;
  std::optional<std::wstring> error;
  try {
    co_await inner;
  }
  catch (const Cancelled&) {
  }
  catch (...) {
    error = AudioFileEditor::Describe(std::current_exception());
  }
  liveOperations--;
  if (error) ShowError(*error);
  FinishCloseIfReady();
}

void MainWindow::ShowError(const std::wstring& message)
{
  if (closing) return;
  SetStatus(message);
  MessageBoxW(hwnd, message.c_str(), L"WPlayer", MB_OK | MB_ICONERROR);
}

void MainWindow::SetStatus(const std::wstring& text)
{
  status.SetText(text);
  statusNotice = true;
  mediaNotice = false;
  SetTimer(hwnd, StatusTimer, StatusNoticeMilliseconds, nullptr);
}

void MainWindow::SetProgress(const std::wstring& text)
{
  KillTimer(hwnd, StatusTimer);
  status.SetText(text);
  statusNotice = true;
  mediaNotice = false;
}

void MainWindow::SetMediaWarning(const std::wstring& text)
{
  SetStatus(text);
  mediaNotice = true;
}

void MainWindow::ShowRestingStatus()
{
  KillTimer(hwnd, StatusTimer);
  statusNotice = false;
  mediaNotice = false;
  status.SetText(RestingStatus());
}

std::wstring MainWindow::RestingStatus() const
{
  const TrackPtr& current = playback ? playback->Current() : nullptr;
  if (!current) return L"Ready";
  const std::wstring name = current->FileName();
  if (playback->IsOpening()) return L"Opening " + name;
  if (playback->IsPlaying()) return L"Playing " + name;
  if (playback->Position() > 0) return L"Paused " + name;
  return L"Stopped " + name;
}

void MainWindow::SaveSoon()
{
  if (!ready || closing) return;
  SetTimer(hwnd, SettingsTimer, 600, nullptr);
}

void MainWindow::SaveSettingsNow()
{
  try {
    store.SaveSettings(settings);
  }
  catch (const AppError& failure) {
    ShowError(failure.Message());
  }
}

// ===================== Selection and memory =======================

void MainWindow::SelectPlaylist(const PlaylistPtr& playlist)
{
  selectedPlaylist = playlist;
  playlistPanel.list.SetSelected(playlist);
  table.ClearSort();
  ShowPlaylist();
  if (!ready) return;
  const TrackPtr remembered = RememberedTrack();
  table.Select(remembered);
  if (remembered) table.ScrollIntoView(remembered);
  settings.selectedPlaylist = playlist ? std::optional<GUID>(playlist->id) : std::nullopt;
  SaveSoon();
}

void MainWindow::ShowPlaylist()
{
  table.SetTracks(selectedPlaylist ? selectedPlaylist->tracks : std::vector<TrackPtr>{});
  fileHeader.SetHeading(selectedPlaylist ? selectedPlaylist->name : L"Select or create a playlist",
    selectedPlaylist ? selectedPlaylist->Summary() : L"");
  playlistPanel.list.Invalidate();
  RefreshFileCommands();
}

void MainWindow::SetSelectedTrack(const TrackPtr& track)
{
  if (track == selectedTrack) return;
  selectedTrack = track;
  RefreshInfo();
  RememberSelection(track);
  ReloadTrackMedia();
}

// The playlist's remembered selection; older settings only know the last played track.
TrackPtr MainWindow::RememberedTrack() const
{
  if (!selectedPlaylist) return nullptr;
  std::optional<GUID> id;
  const PlaylistMemory* memory = settings.Recall(selectedPlaylist->id);
  if (memory) id = memory->track;
  else if (settings.lastPlayedPlaylist && *settings.lastPlayedPlaylist == selectedPlaylist->id) id = settings.lastPlayedTrack;
  TrackPtr found = id ? selectedPlaylist->Find(*id) : nullptr;
  if (!found && !selectedPlaylist->tracks.empty()) found = selectedPlaylist->tracks.front();
  return found;
}

PlaylistMemory* MainWindow::MemoryFor(const GUID& playlist)
{
  for (PlaylistMemory& memory : settings.playlistMemory) {
    if (memory.playlist == playlist) return &memory;
  }
  return nullptr;
}

void MainWindow::RememberSelection(const TrackPtr& track)
{
  if (!ready || !track || !selectedPlaylist) return;
  const auto& tracks = selectedPlaylist->tracks;
  if (std::find(tracks.begin(), tracks.end(), track) == tracks.end()) return;
  const PlaylistMemory* memory = settings.Recall(selectedPlaylist->id);
  double position = 0;
  if (playback->Current() == track && !playback->IsOpening() && !resuming) position = playback->Position();
  else if (memory && memory->track == track->id) position = memory->position;
  settings.Remember(selectedPlaylist->id, track->id, position);
  SaveSoon();
}

// Keeps the playing playlist's memory at the current position while it still refers to the playing track.
void MainWindow::RememberPlayingPosition()
{
  if (resuming || !playback || playback->IsOpening() || !playback->Current() || !playingPlaylist) return;
  PlaylistMemory* memory = MemoryFor(playingPlaylist->id);
  if (memory && memory->track == playback->Current()->id) memory->position = playback->Position();
}

void MainWindow::RefreshInfo()
{
  TrackInfo info;
  if (!selectedTrack) {
    info.title = L"Select an audio file";
    info.artistAlbum = L"Add files to a playlist, then double-click a row to listen.";
    info.format = L"RAW / PCM, WAV, MP3 and WMA  |  Mono and stereo playback";
    details.SetInfo(std::move(info));
    return;
  }
  const Track& track = *selectedTrack;
  info.title = IsBlank(track.title) ? track.FileName() : track.title;
  info.artistAlbum = Join({ IsBlank(track.artist) ? L"" : track.artist, IsBlank(track.album) ? L"" : track.album }, L"  /  ");
  const std::wstring channels = track.channels <= 0 ? L""
    : track.channels == 2 ? L"Stereo (2 channels)" : std::to_wstring(track.channels) + L" channel";
  info.format = Join({ track.Format(), track.sampleRate > 0 ? FormatThousands(static_cast<uint64_t>(track.sampleRate)) + L" Hz" : L"",
    channels, track.bitsPerSample > 0 ? std::to_wstring(track.bitsPerSample) + L"-bit" : L"", track.DurationText(),
    Megabytes(track.size) + L" MB" }, L"   |   ");
  info.path = track.filePath;
  info.issue = track.issue;
  details.SetInfo(std::move(info));
}

void MainWindow::RefreshFileCommands()
{
  const bool hasPlaylist = selectedPlaylist != nullptr;
  fileHeader.add->enabled = hasPlaylist;
  fileHeader.fetch->enabled = hasPlaylist && !editingFiles;
  fileHeader.edit->enabled = !editingFiles && !table.Selected().empty();
  fileHeader.Invalidate();
}

void MainWindow::RefreshLibrarySummary()
{
  status.SetSummary(std::to_wstring(playlists.size()) + L" playlists");
}

// ===================== Playback =======================

/*****************************************************************************
 * MainWindow::Play
 *
 * User-started playback of a playlist's remembered track continues where
 * it was left (opened paused, seeked, then started); replaying the open
 * file restarts it.
 *
 *****************************************************************************/
Task MainWindow::Play(TrackPtr track, PlaylistPtr playlist, bool recordSelection, bool resume)
{
  if (!playlist || !track || closing) co_return;
  RememberPlayingPosition();
  double start = 0;
  const PlaylistMemory* memory = settings.Recall(playlist->id);
  if (resume && playback->Current() != track && memory && memory->track == track->id) start = memory->position;
  if (playingPlaylist != playlist) order.Reset();
  playingPlaylist = playlist;
  if (recordSelection) order.Select(track->id);
  settings.Remember(playlist->id, track->id, start);
  resuming = true;
  std::exception_ptr failure;
  try {
    co_await Opening{ *playback, track, settings, start <= 0 };
    const bool opened = playback && playback->Current() == track && !playback->IsOpening();
    if (start > 0 && opened) {
      if (start < playback->Duration() - 0.5) playback->Seek(start);
      else start = 0;
      playback->Toggle();
    }
  }
  catch (...) {
    failure = std::current_exception();
  }
  resuming = false;
  if (failure) std::rethrow_exception(failure);
  if (closing || !playback) co_return;
  if (playback->Current() == track) {
    settings.lastPlayedPlaylist = playlist->id;
    settings.lastPlayedTrack = track->id;
    RememberPlayingPosition();
    SaveSoon();
    if (start > 0) SetStatus(L"Resuming " + track->FileName() + L" at " + TimeText(start));
    else ShowRestingStatus();
  }
  UpdatePlayback();
}

Task MainWindow::PlayPause()
{
  if (playback->Current()) {
    playback->Toggle();
    co_return;
  }
  TrackPtr track = selectedTrack;
  if (!track && selectedPlaylist && !selectedPlaylist->tracks.empty()) track = selectedPlaylist->tracks.front();
  if (track) co_await Play(track, selectedPlaylist);
}

Task MainWindow::Advance(bool previous, bool ended)
{
  const PlaylistPtr playlist = playingPlaylist ? playingPlaylist : selectedPlaylist;
  if (!playlist || closing) co_return;
  std::vector<GUID> ids;
  for (const TrackPtr& track : playlist->tracks) ids.push_back(track->id);
  const std::optional<GUID> current = playback->Current() ? std::optional<GUID>(playback->Current()->id) : std::nullopt;
  const std::optional<GUID> next = previous ? order.Previous(ids, current, settings.mode) : order.Next(ids, current, settings.mode, ended);
  if (!next) {
    playback->Stop();
    SetStatus(settings.mode == PlaybackMode::SingleFile ? L"End of file" : L"End of playlist");
    co_return;
  }
  const TrackPtr track = playlist->Find(*next);
  if (!track) co_return;
  if (selectedPlaylist == playlist) {
    table.Select(track);
    table.ScrollIntoView(track);
  }
  co_await Play(track, playlist, false, false);
}

void MainWindow::UpdatePlayback()
{
  const TrackPtr& current = playback->Current();
  const bool known = current && playingPlaylist;
  controls.SetNowPlaying(known ? playingPlaylist->name + L"  /  " + current->FileName() : L"No track playing", known);
  const wchar_t* state = playback->IsOpening() ? L"Opening..." : playback->IsPlaying() ? L"Playing"
    : current && playback->Position() > 0 ? L"Paused" : L"Stopped";
  controls.SetState(state);
  controls.play->glyph = playback->IsPlaying() ? 0xE769 : 0xE768;
  controls.play->tooltip = playback->IsPlaying() ? L"Pause (Space)" : L"Play (Space)";
  controls.Invalidate();
  table.Invalidate();
  if (!statusNotice) status.SetText(RestingStatus());
  UpdatePosition();
}

void MainWindow::UpdatePosition()
{
  if (!playback) return;
  RememberPlayingPosition();
  UpdateLyrics();
  if (seeking) return;
  Widget& position = *controls.position;
  const double maximum = std::max(1.0, playback->Duration());
  const double value = std::clamp(playback->Position(), 0.0, maximum);
  const bool enabled = playback->Duration() > 0 && !playback->IsOpening();
  const bool changed = position.maximum != maximum || position.value != value || position.enabled != enabled;
  position.maximum = maximum;
  position.value = value;
  position.enabled = enabled;
  controls.SetTime(TimeText(playback->Position()) + L" / " + TimeText(playback->Duration()));
  if (changed) controls.Invalidate();
}

void MainWindow::UpdateLyrics()
{
  const TrackPtr& current = playback->Current();
  const bool selectedPlaying = current && selectedTrack && current->id == selectedTrack->id;
  const int index = selectedPlaying ? currentLyrics.FindLine(playback->Position()) : -1;
  if (index == currentLyric) return;
  currentLyric = index;
  details.lyrics.SetCurrent(index);
}

void MainWindow::FinishSeek()
{
  if (!seeking) return;
  seeking = false;
  if (!ready) return;
  playback->Seek(controls.position->value);
}

void MainWindow::SetVolume(double volume)
{
  if (!ready) return;
  settings.volume = volume;
  playback->SetVolume(volume);
  controls.volume->value = volume;
  controls.SetVolumeText(Percent(volume));
  controls.mute->glyph = volume == 0 ? 0xE74F : 0xE767;
  controls.Invalidate();
  SaveSoon();
}

void MainWindow::ToggleMute()
{
  const double volume = controls.volume->value;
  if (volume > 0) {
    unmutedVolume = volume;
    SetVolume(0);
  }
  else {
    SetVolume(unmutedVolume);
  }
}

void MainWindow::ShowPlayingTrack()
{
  const TrackPtr track = playback->Current();
  const PlaylistPtr playlist = playingPlaylist;
  if (!track || !playlist) return;
  if (selectedPlaylist != playlist) SelectPlaylist(playlist);
  table.Select(track);
  table.ScrollIntoView(track);
  SetFocus(table.Handle());
}

// ===================== Artwork and lyrics =======================

void MainWindow::ReloadTrackMedia()
{
  if (mediaNotice) ShowRestingStatus();
  StartOperation(LoadArtwork(selectedTrack));
  StartOperation(LoadLyrics(selectedTrack));
}

Task MainWindow::LoadArtwork(TrackPtr track)
{
  artworkToken->store(true);
  const CancelToken token = artworkToken = NewCancelToken();
  details.SetCover(nullptr);
  if (!track || closing) co_return;
  const std::wstring path = track->filePath;
  pendingMediaLoads++;
  ArtworkResult result;
  std::exception_ptr failure;
  try {
    result = co_await Background([path, token] { return Artwork::Load(path, token); });
  }
  catch (...) {
    failure = std::current_exception();
  }
  pendingMediaLoads--;
  if (token->load() || closing || selectedTrack != track) co_return;
  if (failure) std::rethrow_exception(failure);
  details.SetCover(result.image);
  if (!result.warning.empty()) SetMediaWarning(result.warning);
}

Task MainWindow::LoadLyrics(TrackPtr track)
{
  lyricsToken->store(true);
  const CancelToken token = lyricsToken = NewCancelToken();
  currentLyrics = {};
  currentLyric = -1;
  details.lyrics.SetDocument(&currentLyrics);
  UpdatePanelLayout();
  if (!track || closing) co_return;
  const std::wstring path = track->filePath;
  pendingMediaLoads++;
  LyricsDocument result;
  std::exception_ptr failure;
  try {
    result = co_await Background([path, token] { return Lyrics::Load(path, token); });
  }
  catch (...) {
    failure = std::current_exception();
  }
  pendingMediaLoads--;
  if (token->load() || closing || selectedTrack != track) co_return;
  if (failure) std::rethrow_exception(failure);
  currentLyrics = std::move(result);
  details.lyrics.SetDocument(&currentLyrics);
  if (!currentLyrics.warning.empty()) SetMediaWarning(currentLyrics.warning);
  UpdatePanelLayout();
  UpdateLyrics();
}

// ===================== Playlists =======================

void MainWindow::EnsureUniqueName(const std::wstring& name, const PlaylistPtr& except) const
{
  for (const PlaylistPtr& playlist : playlists) {
    if (playlist != except && EqualsIgnoreCase(playlist->name, name)) throw AppError(L"A playlist with that name already exists.");
  }
}

void MainWindow::NewPlaylist()
{
  std::vector<std::wstring> names;
  for (const PlaylistPtr& playlist : playlists) names.push_back(playlist->name);
  const std::optional<Dialogs::NewPlaylist> choice = Dialogs::CreatePlaylist(hwnd, settings, names);
  if (!choice) return;
  try {
    EnsureUniqueName(choice->name, nullptr);
    auto playlist = std::make_shared<Playlist>();
    playlist->name = choice->name;
    playlist->tracks = choice->tracks;
    playlist->Renumber();
    store.Save(*playlist);
    playlists.push_back(playlist);
    settings.playlistOrder.clear();
    for (const PlaylistPtr& item : playlists) settings.playlistOrder.push_back(item->id);
    playlistPanel.list.SetPlaylists(playlists);
    SelectPlaylist(playlist);
    playlistPanel.list.ScrollIntoView(playlist);
    RefreshLibrarySummary();
    SaveSoon();
    SetStatus(L"Created \"" + playlist->name + L"\"");
  }
  catch (const AppError& failure) {
    ShowError(failure.Message());
  }
}

void MainWindow::ShowPlaylistOptions(const PlaylistPtr& playlist, POINT screen)
{
  constexpr UINT Rename = 1;
  constexpr UINT Delete = 2;
  HMENU popup = CreatePopupMenu();
  AppendMenuW(popup, MF_STRING, Rename, L"&Rename...");
  AppendMenuW(popup, MF_STRING, Delete, L"&Delete playlist...");
  const UINT chosen = Theme::TrackMenu(popup, TPM_RETURNCMD | TPM_LEFTALIGN | TPM_TOPALIGN | TPM_LEFTBUTTON, screen.x, screen.y, hwnd);
  DestroyMenu(popup);
  if (chosen == Rename) RenamePlaylist(playlist);
  if (chosen == Delete) DeletePlaylist(playlist);
}

void MainWindow::RenamePlaylist(const PlaylistPtr& playlist)
{
  const std::optional<std::wstring> name = Dialogs::RenamePlaylist(hwnd, playlist->name);
  if (!name) return;
  try {
    EnsureUniqueName(*name, playlist);
    Playlist candidate;
    candidate.id = playlist->id;
    candidate.name = *name;
    candidate.tracks = playlist->tracks;
    store.Save(candidate);
    playlist->name = candidate.name;
    playlistPanel.list.Invalidate();
    if (playlist == selectedPlaylist) fileHeader.SetHeading(playlist->name, playlist->Summary());
    UpdatePlayback();
    SetStatus(L"Renamed playlist to \"" + playlist->name + L"\"");
  }
  catch (const AppError& failure) {
    ShowError(failure.Message());
  }
}

void MainWindow::DeletePlaylist(const PlaylistPtr& playlist)
{
  const std::wstring question = L"Delete playlist \"" + playlist->name + L"\"?\n\nYour audio files will not be deleted.";
  const int answer = MessageBoxW(hwnd, question.c_str(), L"Delete playlist", MB_YESNO | MB_ICONQUESTION | MB_DEFBUTTON2);
  if (answer != IDYES) return;
  try {
    store.Delete(*playlist);
    if (playingPlaylist == playlist) {
      playback->Close();
      playingPlaylist = nullptr;
      order.Reset();
    }
    std::erase(playlists, playlist);
    settings.Forget(playlist->id);
    settings.playlistOrder.clear();
    for (const PlaylistPtr& item : playlists) settings.playlistOrder.push_back(item->id);
    playlistPanel.list.SetPlaylists(playlists);
    if (!selectedPlaylist || selectedPlaylist == playlist) SelectPlaylist(playlists.empty() ? nullptr : playlists.front());
    else playlistPanel.list.SetSelected(selectedPlaylist);
    RefreshLibrarySummary();
    UpdatePlayback();
    SaveSoon();
    SetStatus(L"Playlist deleted; audio files kept");
  }
  catch (const AppError& failure) {
    ShowError(failure.Message());
  }
}

// The new order is saved before it is shown, so a failed save leaves both alike.
void MainWindow::ReorderPlaylists(const std::vector<PlaylistPtr>& moving, int insertion)
{
  try {
    std::vector<PlaylistPtr> ordered = Reordering::Move(playlists, moving, insertion);
    std::vector<GUID> previous = settings.playlistOrder;
    settings.playlistOrder.clear();
    for (const PlaylistPtr& playlist : ordered) settings.playlistOrder.push_back(playlist->id);
    try {
      store.SaveSettings(settings);
    }
    catch (const AppError&) {
      settings.playlistOrder = std::move(previous);
      throw;
    }
    playlists = std::move(ordered);
    playlistPanel.list.SetPlaylists(playlists);
    playlistPanel.list.SetSelected(selectedPlaylist);
    SetStatus(L"Playlist order saved");
  }
  catch (const AppError& failure) {
    ShowError(failure.Message());
  }
}

// ===================== Files =======================

void MainWindow::AddFiles()
{
  if (!selectedPlaylist) {
    SetStatus(L"Create or select a playlist before adding files");
    return;
  }
  std::vector<std::wstring> paths = Dialogs::PickAudioFiles(hwnd, L"Add files to playlist");
  if (!paths.empty()) StartOperation(AddPaths(std::move(paths)));
}

/*****************************************************************************
 * MainWindow::AddPaths
 *
 * Imports on a worker thread, then saves a candidate playlist before the
 * shown one changes, so a failed save leaves both alike.
 *
 *****************************************************************************/
Task MainWindow::AddPaths(std::vector<std::wstring> paths)
{
  const PlaylistPtr target = selectedPlaylist;
  if (!target) {
    SetStatus(L"Create or select a playlist before adding files");
    co_return;
  }
  SetProgress(L"Reading audio information...");
  std::vector<std::wstring> existing;
  for (const TrackPtr& track : target->tracks) existing.push_back(track->filePath);
  const PlayerSettings snapshot = settings;
  const CancelToken token = lifetime;
  ImportResult result;
  std::exception_ptr failure;
  try {
    result = co_await Background([paths, existing, snapshot, token] { return TrackImporter::Import(paths, existing, snapshot, token); });
  }
  catch (...) {
    failure = std::current_exception();
  }
  if (lifetime->load() || closing) co_return;
  if (failure && IsCancellation(failure)) {
    ShowRestingStatus();
    co_return;
  }
  if (failure) throw AppError(L"Cannot add files: " + AudioFileEditor::Describe(failure));
  if (std::find(playlists.begin(), playlists.end(), target) == playlists.end()) {
    ShowRestingStatus();
    co_return;
  }
  std::vector<TrackPtr> added;
  for (const TrackPtr& track : result.tracks) {
    const bool duplicate = std::any_of(target->tracks.begin(), target->tracks.end(),
      [&](const TrackPtr& item) { return EqualsIgnoreCase(item->filePath, track->filePath); });
    if (!duplicate) added.push_back(track);
  }
  Playlist candidate;
  candidate.id = target->id;
  candidate.name = target->name;
  candidate.tracks = target->tracks;
  candidate.tracks.insert(candidate.tracks.end(), added.begin(), added.end());
  candidate.Renumber();
  store.Save(candidate);
  target->tracks = std::move(candidate.tracks);
  target->Renumber();
  if (target == selectedPlaylist) {
    ShowPlaylist();
    if (!selectedTrack && !target->tracks.empty()) table.Select(target->tracks.front());
  }
  SetStatus(L"Added " + std::to_wstring(added.size()) + L" file(s) to " + target->name);
  if (!result.warnings.empty()) {
    std::wstring text;
    const size_t shown = std::min<size_t>(15, result.warnings.size());
    for (size_t i = 0; i < shown; i++) text += (i > 0 ? L"\n" : L"") + result.warnings[i];
    MessageBoxW(hwnd, text.c_str(), L"File import notes", MB_OK | MB_ICONWARNING);
  }
}

void MainWindow::RemoveTracks(const std::vector<TrackPtr>& tracks)
{
  if (!selectedPlaylist || tracks.empty() || editingFiles) return;
  const PlaylistPtr playlist = selectedPlaylist;
  auto removed = [&](const TrackPtr& track) { return std::find(tracks.begin(), tracks.end(), track) != tracks.end(); };
  try {
    Playlist candidate;
    candidate.id = playlist->id;
    candidate.name = playlist->name;
    for (const TrackPtr& track : playlist->tracks) {
      if (!removed(track)) candidate.tracks.push_back(track);
    }
    store.Save(candidate);
    const bool removesCurrent = playback->Current() && playingPlaylist == playlist && removed(playback->Current());
    if (removesCurrent) {
      playback->Close();
      playingPlaylist = nullptr;
    }
    std::erase_if(playlist->tracks, removed);
    playlist->Renumber();
    ShowPlaylist();
    SetSelectedTrack(table.Primary());
    RefreshInfo();
    UpdatePlayback();
    SetStatus(L"Removed " + std::to_wstring(tracks.size()) + L" file(s) from playlist; audio files kept");
  }
  catch (const AppError& failure) {
    ShowError(failure.Message());
  }
}

void MainWindow::MoveTrack(int offset)
{
  if (!selectedPlaylist || !selectedTrack) return;
  const auto& tracks = selectedPlaylist->tracks;
  const auto found = std::find(tracks.begin(), tracks.end(), selectedTrack);
  if (found == tracks.end()) return;
  const int index = static_cast<int>(found - tracks.begin());
  const int destination = index + offset;
  if (destination < 0 || destination >= static_cast<int>(tracks.size())) return;
  ReorderTracks({ selectedTrack }, offset > 0 ? destination + 1 : destination);
}

void MainWindow::ReorderTracks(const std::vector<TrackPtr>& moving, int insertion)
{
  if (!selectedPlaylist) return;
  try {
    std::vector<TrackPtr> ordered = Reordering::Move(selectedPlaylist->tracks, moving, insertion);
    Playlist candidate;
    candidate.id = selectedPlaylist->id;
    candidate.name = selectedPlaylist->name;
    candidate.tracks = ordered;
    store.Save(candidate);
    const std::vector<TrackPtr> selected = table.Selected();
    const TrackPtr primary = selectedTrack;
    table.ClearSort();
    selectedPlaylist->tracks = std::move(ordered);
    selectedPlaylist->Renumber();
    table.SetTracks(selectedPlaylist->tracks);
    table.SetSelection(selected, primary);
    if (primary) table.ScrollIntoView(primary);
    SetStatus(L"File order saved");
  }
  catch (const AppError& failure) {
    ShowError(failure.Message());
  }
}

void MainWindow::RefreshRaw(Track& track)
{
  try {
    PcmWave::ReadMetadata(track, settings);
    track.issue.clear();
  }
  catch (const AppError& failure) {
    track.issue = failure.Message();
  }
}

/*****************************************************************************
 * MainWindow::EditSettings
 *
 * The settings are saved before they take effect; a failed save restores
 * the previous values. A changed raw format re-reads every raw file and
 * reopens a loaded raw file under the new format.
 *
 *****************************************************************************/
Task MainWindow::EditSettings()
{
  const std::optional<Dialogs::SettingsChoice> choice = Dialogs::EditSettings(hwnd, settings);
  if (!choice || closing) co_return;
  const bool rawChanged = choice->sampleRate != settings.rawSampleRate || choice->channels != settings.rawChannels ||
    choice->bits != settings.rawBitsPerSample;
  const PlayerSettings previous = settings;
  settings.rawSampleRate = choice->sampleRate;
  settings.rawChannels = choice->channels;
  settings.rawBitsPerSample = choice->bits;
  settings.winsapPath = choice->winsapPath;
  settings.theme = choice->theme;
  settings.accent = choice->accent;
  settings.netEaseLyrics = choice->netEaseLyrics;
  std::optional<std::wstring> error;
  try {
    store.SaveSettings(settings);
  }
  catch (const AppError& failure) {
    error = failure.Message();
  }
  if (error) {
    settings.rawSampleRate = previous.rawSampleRate;
    settings.rawChannels = previous.rawChannels;
    settings.rawBitsPerSample = previous.rawBitsPerSample;
    settings.winsapPath = previous.winsapPath;
    settings.theme = previous.theme;
    settings.accent = previous.accent;
    settings.netEaseLyrics = previous.netEaseLyrics;
    ShowError(*error);
    co_return;
  }
  ApplyTheme();
  status.SetRaw(RawText(settings));
  if (rawChanged) {
    for (const PlaylistPtr& playlist : playlists) {
      for (const TrackPtr& track : playlist->tracks) {
        if (track->IsRaw() && FileExists(track->filePath)) RefreshRaw(*track);
      }
    }
    RefreshInfo();
    table.Refresh();
    const TrackPtr current = playback->Current();
    if (current && current->IsRaw()) co_await Opening{ *playback, current, settings, playback->IsPlaying() };
    UpdatePlayback();
  }
  SetStatus(L"Settings saved");
}

void MainWindow::OpenWinsap()
{
  if (!selectedTrack) return;
  const TrackPtr track = selectedTrack;
  std::optional<std::wstring> executable = WinsapLauncher::FindExecutable(settings.winsapPath);
  if (!executable) {
    const std::vector<std::wstring> picked = Dialogs::PickFiles(hwnd, L"Locate WinSap", L"WinSap executable (*.exe)", L"*.exe", false);
    if (picked.empty()) return;
    executable = picked.front();
    settings.winsapPath = *executable;
    SaveSoon();
  }
  try {
    WinsapLauncher::Launch(*executable, track->filePath);
    SetStatus(L"Sent original file to WinSap: " + track->FileName());
  }
  catch (const AppError& failure) {
    ShowError(failure.Message());
  }
}

void MainWindow::ShowInExplorer()
{
  if (!selectedTrack) return;
  const std::wstring arguments = L"/select,\"" + selectedTrack->filePath + L"\"";
  const HINSTANCE started = ShellExecuteW(hwnd, nullptr, L"explorer.exe", arguments.c_str(), nullptr, SW_SHOWNORMAL);
  const bool failed = reinterpret_cast<INT_PTR>(started) <= 32;
  if (failed) ShowError(L"Could not open Explorer: " + SystemMessage(GetLastError()));
}

void MainWindow::OpenLibraryFolder()
{
  const std::wstring arguments = L"\"" + store.Root() + L"\"";
  const HINSTANCE started = ShellExecuteW(hwnd, nullptr, L"explorer.exe", arguments.c_str(), nullptr, SW_SHOWNORMAL);
  const bool failed = reinterpret_cast<INT_PTR>(started) <= 32;
  if (failed) ShowError(L"Could not open Explorer: " + SystemMessage(GetLastError()));
}

// ===================== Window layout and closing =======================

/*****************************************************************************
 * MainWindow::RestoreWindowLayout
 *
 * settings.json keeps 1.x's WindowLayout: the normal rectangle exactly as
 * GetWindowPlacement reports it, the playlist width in DIPs and the file
 * panel's share of the column. Windows moves a rectangle whose monitor is
 * gone back onto a visible one. Without a layout the window is centred on
 * the monitor under the pointer, as WPF's CenterScreen does.
 *
 *****************************************************************************/
void MainWindow::RestoreWindowLayout()
{
  std::optional<std::wstring> error;
  if (settings.layout) {
    try {
      settings.layout->Validate();
    }
    catch (const AppError& failure) {
      error = failure.Message();
    }
  }
  if (settings.layout && !error) {
    const WindowLayout& layout = *settings.layout;
    playlistWidth = layout.playlistWidth;
    fileFraction = layout.filePanelFraction;
    WINDOWPLACEMENT placement{ sizeof(placement) };
    placement.showCmd = SW_HIDE;
    placement.rcNormalPosition = { layout.left, layout.top, layout.left + layout.width, layout.top + layout.height };
    const BOOL placed = SetWindowPlacement(hwnd, &placement);
    if (!placed) error = L"Cannot restore the WPlayer window position. " + SystemMessage(GetLastError());
    startMaximized = layout.maximized;
  }
  if (!settings.layout || error) {
    POINT cursor{};
    GetCursorPos(&cursor);
    MONITORINFO monitor{ sizeof(monitor) };
    GetMonitorInfoW(MonitorFromPoint(cursor, MONITOR_DEFAULTTOPRIMARY), &monitor);
    const float s = Scale();
    const RECT& work = monitor.rcWork;
    const int width = std::min(static_cast<int>(std::lround(DefaultWidth * s)), static_cast<int>(work.right - work.left));
    const int height = std::min(static_cast<int>(std::lround(DefaultHeight * s)), static_cast<int>(work.bottom - work.top));
    SetWindowPos(hwnd, nullptr, work.left + (work.right - work.left - width) / 2, work.top + (work.bottom - work.top - height) / 2,
      width, height, SWP_NOZORDER | SWP_NOACTIVATE);
  }
  if (error) {
    const std::wstring message = *error;
    Async::Post([this, message] { ShowError(message); });
  }
}

void MainWindow::CaptureWindowLayout()
{
  WINDOWPLACEMENT placement{ sizeof(placement) };
  const BOOL captured = GetWindowPlacement(hwnd, &placement);
  if (!captured) throw AppError(L"Cannot save the WPlayer window position. " + SystemMessage(GetLastError()));
  RECT client{};
  GetClientRect(hwnd, &client);
  WindowLayout layout;
  const RECT& normal = placement.rcNormalPosition;
  layout.left = normal.left;
  layout.top = normal.top;
  layout.width = normal.right - normal.left;
  layout.height = normal.bottom - normal.top;
  layout.maximized = IsZoomed(hwnd) || (IsIconic(hwnd) && (placement.flags & WPF_RESTORETOMAXIMIZED) != 0);
  const bool hasClient = client.right > 0;
  layout.playlistWidth = hasClient ? PlaylistWidth(client.right / Scale() - 2 * Margin) : playlistWidth;
  layout.filePanelFraction = CurrentFileFraction();
  settings.layout = layout;
}

/*****************************************************************************
 * MainWindow::Close
 *
 * 1.x Window_Closing: refused while files are being edited; otherwise the
 * settings with the window layout are saved at once (a failed save keeps
 * the window open), and the window is destroyed after every running
 * operation has finished.
 *
 *****************************************************************************/
void MainWindow::Close()
{
  if (closing) return;
  if (editingFiles) {
    SetStatus(L"Wait for file editing to finish before closing WPlayer");
    return;
  }
  KillTimer(hwnd, SettingsTimer);
  RememberPlayingPosition();
  try {
    CaptureWindowLayout();
    store.SaveSettings(settings);
  }
  catch (const AppError& failure) {
    ShowError(failure.Message());
    return;
  }
  closing = true;
  ready = false;
  seeking = false;
  if (dragging != Drag::None) ReleaseCapture();
  lifetime->store(true);
  artworkToken->store(true);
  lyricsToken->store(true);
  KillTimer(hwnd, PositionTimer);
  playback->Close();
  FinishCloseIfReady();
}

void MainWindow::FinishCloseIfReady()
{
  if (!closing || liveOperations > 0 || !hwnd || !IsWindow(hwnd)) return;
  playback.reset();
  DestroyWindow(hwnd);
}

// ===== UI test capture =====

/*****************************************************************************
 * MainWindow::CaptureClient
 *
 * Direct2D output never reaches the DWM redirection surface that PrintWindow
 * reads while the session is locked, so the UI tests ask the window to draw
 * itself. Each panel renders through WM_PRINTCLIENT into its own bitmap,
 * which is copied to the panel's offset; the result is written as PNG to
 * WPLAYER_CAPTURE_PATH. The hook only exists when that variable is set.
 *
 *****************************************************************************/
HRESULT MainWindow::CaptureClient()
{
  RECT client{};
  GetClientRect(hwnd, &client);
  const HDC screen = GetDC(nullptr);
  const HDC target = CreateCompatibleDC(screen);
  BITMAPINFO info{};
  info.bmiHeader = { sizeof(BITMAPINFOHEADER), client.right, -client.bottom, 1, 32, BI_RGB };
  void* bits = nullptr;
  const HBITMAP bitmap = CreateDIBSection(screen, &info, DIB_RGB_COLORS, &bits, nullptr, 0);
  const HGDIOBJ previous = SelectObject(target, bitmap);
  SendMessageW(hwnd, WM_PRINTCLIENT, reinterpret_cast<WPARAM>(target), PRF_CLIENT);

  std::vector<HWND> children;
  EnumChildWindows(hwnd, [](HWND child, LPARAM list) {
    reinterpret_cast<std::vector<HWND>*>(list)->push_back(child);
    return TRUE;
  }, reinterpret_cast<LPARAM>(&children));
  for (const HWND child : children) {
    if (!IsWindowVisible(child)) continue;
    RECT bounds{};
    GetWindowRect(child, &bounds);
    MapWindowPoints(nullptr, hwnd, reinterpret_cast<POINT*>(&bounds), 2);
    const int width = bounds.right - bounds.left;
    const int height = bounds.bottom - bounds.top;
    if (width <= 0 || height <= 0) continue;
    const HDC layer = CreateCompatibleDC(screen);
    BITMAPINFO layerInfo{};
    layerInfo.bmiHeader = { sizeof(BITMAPINFOHEADER), width, -height, 1, 32, BI_RGB };
    void* layerBits = nullptr;
    const HBITMAP layerBitmap = CreateDIBSection(screen, &layerInfo, DIB_RGB_COLORS, &layerBits, nullptr, 0);
    const HGDIOBJ layerPrevious = SelectObject(layer, layerBitmap);
    SendMessageW(child, WM_PRINTCLIENT, reinterpret_cast<WPARAM>(layer), PRF_CLIENT);
    BitBlt(target, bounds.left, bounds.top, width, height, layer, 0, 0, SRCCOPY);
    SelectObject(layer, layerPrevious);
    DeleteObject(layerBitmap);
    DeleteDC(layer);
  }
  GdiFlush();

  ComPtr<IWICImagingFactory> factory;
  ComPtr<IWICStream> stream;
  ComPtr<IWICBitmapEncoder> encoder;
  ComPtr<IWICBitmapFrameEncode> frame;
  HRESULT hr = CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory));
  if (SUCCEEDED(hr)) hr = factory->CreateStream(&stream);
  if (SUCCEEDED(hr)) hr = stream->InitializeFromFilename(capturePath.c_str(), GENERIC_WRITE);
  if (SUCCEEDED(hr)) hr = factory->CreateEncoder(GUID_ContainerFormatPng, nullptr, &encoder);
  if (SUCCEEDED(hr)) hr = encoder->Initialize(stream.Get(), WICBitmapEncoderNoCache);
  if (SUCCEEDED(hr)) hr = encoder->CreateNewFrame(&frame, nullptr);
  if (SUCCEEDED(hr)) hr = frame->Initialize(nullptr);
  if (SUCCEEDED(hr)) hr = frame->SetSize(static_cast<UINT>(client.right), static_cast<UINT>(client.bottom));
  // The PNG encoder may pick 24 bpp; WriteSource converts from the DIB layout.
  ComPtr<IWICBitmap> source;
  const UINT stride = static_cast<UINT>(client.right) * 4;
  if (SUCCEEDED(hr)) hr = factory->CreateBitmapFromMemory(static_cast<UINT>(client.right), static_cast<UINT>(client.bottom),
    GUID_WICPixelFormat32bppBGR, stride, stride * static_cast<UINT>(client.bottom), static_cast<BYTE*>(bits), &source);
  if (SUCCEEDED(hr)) hr = frame->WriteSource(source.Get(), nullptr);
  if (SUCCEEDED(hr)) hr = frame->Commit();
  if (SUCCEEDED(hr)) hr = encoder->Commit();

  SelectObject(target, previous);
  DeleteObject(bitmap);
  DeleteDC(target);
  ReleaseDC(nullptr, screen);
  return hr;
}
} // namespace wplayer
