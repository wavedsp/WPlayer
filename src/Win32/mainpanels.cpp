/************************************************************************
 *
 *  WPlayer - Main window panels
 *
 *  FILE:      mainpanels.cpp
 *
 *  PURPOSE:   Painting and hit-testing for the main window's panels. The
 *             dimensions are MainWindow.xaml's: margins, paddings and the
 *             App.xaml control sizes, in device-independent pixels.
 *
 *  Update:    2026.11 Native Win32 port (2.0.0)
 *
 ************************************************************************/

#include "mainpanels.h"

#include "theme.h"

#include <windowsx.h>

#include <algorithm>
#include <cmath>

namespace wplayer {

namespace {

constexpr float IconWidth = 34;
constexpr float IconHeight = 30;
constexpr float IconSlot = 40;          // IconButton plus its 3 DIP margin on both sides
constexpr float PlaylistPitch = 52;     // 48 DIP item plus the 2 DIP top and bottom margins
constexpr float PlaylistItem = 48;
constexpr float AutoscrollEdge = 24;
constexpr UINT_PTR AutoscrollTimer = 1;
const wchar_t PlaylistNote[] = L"Listening lists are saved automatically. Removing an item never deletes its audio file.";

TextStyle Plain(float size = 13)
{
  TextStyle style;
  style.size = size;
  return style;
}

TextStyle Semibold(float size = 13)
{
  TextStyle style = Plain(size);
  style.semibold = true;
  return style;
}

TextStyle Wrapped(float size = 13)
{
  TextStyle style = Plain(size);
  style.wrap = true;
  style.ellipsis = false;
  style.centerVertically = false;
  return style;
}

TextStyle IconStyle()
{
  TextStyle style;
  style.font = TextFont::Icon;
  style.size = 16;
  style.align = DWRITE_TEXT_ALIGNMENT_CENTER;
  style.ellipsis = false;
  return style;
}

// One shared handler for the list scrollbars, which all scroll in DIPs.
float ScrollTarget(HWND window, WPARAM wParam, float offset, float line, float page, float scale)
{
  SCROLLINFO info{ sizeof(info), SIF_ALL };
  GetScrollInfo(window, SB_VERT, &info);
  switch (LOWORD(wParam)) {
  case SB_LINEUP: return offset - line;
  case SB_LINEDOWN: return offset + line;
  case SB_PAGEUP: return offset - page;
  case SB_PAGEDOWN: return offset + page;
  case SB_TOP: return 0;
  case SB_BOTTOM: return 1e9f;
  case SB_THUMBTRACK:
  case SB_THUMBPOSITION: return info.nTrackPos / scale;
  }
  return offset;
}

void SetScroll(HWND window, float content, float view, float offset, float scale)
{
  SCROLLINFO info{ sizeof(info), SIF_RANGE | SIF_PAGE | SIF_POS };
  info.nMin = 0;
  info.nMax = static_cast<int>(std::ceil(content * scale)) - 1;
  info.nPage = static_cast<UINT>(std::max(0.0f, view) * scale);
  info.nPos = static_cast<int>(offset * scale);
  const bool needed = content > view + 0.5f;
  ShowScrollBar(window, SB_VERT, needed);
  if (needed) SetScrollInfo(window, SB_VERT, &info, TRUE);
}

float WheelDistance(WPARAM wParam)
{
  UINT lines = 3;
  SystemParametersInfoW(SPI_GETWHEELSCROLLLINES, 0, &lines, 0);
  return GET_WHEEL_DELTA_WPARAM(wParam) / static_cast<float>(WHEEL_DELTA) * static_cast<float>(lines) * 16;
}

} // namespace

// ===================== Status bar =======================

HWND StatusBar::Create(HWND parent)
{
  Panel::Create(parent);
  region = &Add(WidgetType::Region);
  raw = &Add(WidgetType::Button);
  raw->tooltip = L"Configure raw PCM sample rate, channels, and bit depth";
  return hwnd;
}

void StatusBar::SetText(const std::wstring& value)
{
  // System messages end in a line break; the bar has room for one line.
  std::wstring line = value;
  std::replace(line.begin(), line.end(), L'\r', L' ');
  std::replace(line.begin(), line.end(), L'\n', L' ');
  while (line.find(L"  ") != std::wstring::npos) line.replace(line.find(L"  "), 2, L" ");
  if (line == text) return;
  text = line;
  region->tooltip = value;
  RefreshTooltip();
  Invalidate();
}

void StatusBar::SetSummary(const std::wstring& value)
{
  if (value == summary) return;
  summary = value;
  OnLayout();
  Invalidate();
}

void StatusBar::SetRaw(const std::wstring& value)
{
  if (value == raw->text) return;
  raw->text = value;
  OnLayout();
  Invalidate();
}

// StatusBar Padding 8,3 plus 3 DIP StatusBarItem padding; the raw button
// (Padding 5,0, MinHeight 22) docks right, then a separator and the summary.
void StatusBar::OnLayout()
{
  const float rawWidth = Gfx::Measure(raw->text, Plain()).width + 12;
  const float right = width - 11;
  raw->rect = { right - rawWidth, (height - 22) / 2, right, (height + 22) / 2 };
  const float summaryWidth = summary.empty() ? 0 : Gfx::Measure(summary, Plain(12)).width + 1;
  separator = raw->rect.left - 7;
  summaryRect = { separator - 7 - summaryWidth, 0, separator - 7, height };
  region->rect = { 11, 0, std::max(11.0f, summaryRect.left - 8), height };
}

void StatusBar::OnPaint(Canvas& c)
{
  const Palette& p = Theme::Current();
  c.Clear(p.headerBackground);
  c.Text(text, region->rect, Plain(12), p.text);
  c.Text(summary, summaryRect, Plain(12), p.text);
  c.Fill(c.Snap(RectF{ separator, 6, separator + 1, height - 6 }), p.panelBorder);
  DrawWidgets(c);
}

// ===================== Playlist list =======================

HWND PlaylistList::Create(HWND parent)
{
  Panel::Create(parent, WS_CHILD | WS_VISIBLE | WS_TABSTOP | WS_VSCROLL | WS_CLIPSIBLINGS);
  tip = &Add(WidgetType::Region);
  tip->visible = false;
  Theme::StyleScrollbars(hwnd);
  UpdateScroll();
  return hwnd;
}

void PlaylistList::ThemeChanged()
{
  Theme::StyleScrollbars(hwnd);
  Panel::ThemeChanged();
}

void PlaylistList::SetPlaylists(const std::vector<PlaylistPtr>& items)
{
  playlists = items;
  const bool kept = std::find(playlists.begin(), playlists.end(), selected) != playlists.end();
  if (!kept) selected = nullptr;
  hotRow = hotOptions = pressedOptions = -1;
  UpdateScroll();
  Invalidate();
}

void PlaylistList::SetSelected(const PlaylistPtr& playlist)
{
  selected = playlist;
  ScrollIntoView(playlist);
  Invalidate();
}

void PlaylistList::ScrollIntoView(const PlaylistPtr& playlist)
{
  const auto found = std::find(playlists.begin(), playlists.end(), playlist);
  if (found == playlists.end()) return;
  const float top = static_cast<float>(found - playlists.begin()) * PlaylistPitch;
  if (top < offset) ScrollTo(top);
  else if (top + PlaylistPitch > offset + height) ScrollTo(top + PlaylistPitch - height);
}

int PlaylistList::RowAt(float y) const
{
  if (y < 0) return -1;
  const int row = static_cast<int>((y + offset) / PlaylistPitch);
  return row < static_cast<int>(playlists.size()) ? row : -1;
}

RectF PlaylistList::RowRect(int row) const
{
  const float top = row * PlaylistPitch + 2 - offset;
  return { 3, top, width - 3, top + PlaylistItem };
}

RectF PlaylistList::OptionsRect(int row) const
{
  const RectF content = RowRect(row).Inset(9, 6, 9, 6);
  return { content.right - IconWidth - 3, content.top + 3, content.right - 3, content.top + 3 + IconHeight };
}

void PlaylistList::OnLayout()
{
  UpdateScroll();
}

void PlaylistList::UpdateScroll()
{
  if (!hwnd) return;
  const float content = PlaylistPitch * static_cast<float>(playlists.size());
  offset = std::clamp(offset, 0.0f, std::max(0.0f, content - height));
  SetScroll(hwnd, content, height, offset, Scale());
}

void PlaylistList::ScrollTo(float value)
{
  const float content = PlaylistPitch * static_cast<float>(playlists.size());
  const float clamped = std::clamp(value, 0.0f, std::max(0.0f, content - height));
  if (clamped == offset) return;
  offset = clamped;
  UpdateScroll();
  Invalidate();
}

void PlaylistList::Choose(int row)
{
  if (row < 0 || row >= static_cast<int>(playlists.size())) return;
  const PlaylistPtr chosen = playlists[row];
  ScrollIntoView(chosen);
  if (chosen == selected) return;
  selected = chosen;
  Invalidate();
  if (onSelect) onSelect(chosen);
}

void PlaylistList::OnPaint(Canvas& c)
{
  const Palette& p = Theme::Current();
  c.Clear(p.surface);
  const TextStyle name = Semibold();
  const TextStyle summary = Plain(11);
  const float nameHeight = Gfx::LineHeight(name);
  const float summaryHeight = Gfx::LineHeight(summary);
  const float stack = nameHeight + 3 + summaryHeight;
  const TextStyle icon = IconStyle();
  for (int i = std::max(0, static_cast<int>(offset / PlaylistPitch)); i < static_cast<int>(playlists.size()); ++i) {
    const RectF row = RowRect(i);
    if (row.top >= height) break;
    const bool isSelected = playlists[i] == selected;
    if (isSelected) c.FillRound(c.Snap(row), 3, p.selection);
    else if (hotRow == i && !dragging) c.FillRound(c.Snap(row), 3, p.controlHover);
    const RectF content = row.Inset(9, 6, 9, 6);
    const RectF options = OptionsRect(i);
    const float top = content.top + (content.Height() - stack) / 2;
    c.Text(playlists[i]->name, { content.left, top, options.left - 3, top + nameHeight }, name, p.text);
    c.Text(playlists[i]->Summary(), { content.left, top + nameHeight + 3, options.left - 3, top + stack }, summary, p.muted);
    const bool hotButton = hotOptions == i;
    const float face = pressedOptions == i && hotButton ? 0.75f : 1.0f;
    if (hotButton) c.FillRound(c.Snap(options), 3, p.controlHover, face);
    c.Text(L"\xE712", options, icon, p.text, face);
  }
  if (insertionLine) c.Line(2, *insertionLine, width - 2, *insertionLine, p.accentText, 2);
  if (playlists.empty()) {
    TextStyle empty = Plain();
    empty.align = DWRITE_TEXT_ALIGNMENT_CENTER;
    empty.wrap = true;
    empty.ellipsis = false;
    c.Text(L"No playlists yet.\nUse + to create your first list.", { 0, 0, width, height }, empty, p.muted);
  }
}

std::optional<int> PlaylistList::InsertionAt(float y, float& lineY) const
{
  const int count = static_cast<int>(playlists.size());
  if (count == 0) return std::nullopt;
  const int row = RowAt(std::max(0.0f, y));
  if (row < 0) {
    lineY = count * PlaylistPitch - offset;
    return count;
  }
  const float top = row * PlaylistPitch - offset;
  const bool after = y - top > PlaylistPitch / 2;
  lineY = after ? top + PlaylistPitch : top + 1;
  return row + (after ? 1 : 0);
}

void PlaylistList::EndDrag(bool drop)
{
  const bool wasDragging = dragging;
  const PlaylistPtr moving = dragCandidate;
  dragging = false;
  dragCandidate = nullptr;
  insertionLine.reset();
  KillTimer(hwnd, AutoscrollTimer);
  Invalidate();
  if (!wasDragging || !drop || !moving) return;
  float line = 0;
  const auto insertion = InsertionAt(lastDragY, line);
  if (insertion && onReorder) onReorder({ moving }, *insertion);
}

void PlaylistList::UpdateTip(int row, float x)
{
  const RectF previous = tip->rect;
  const std::wstring previousText = tip->tooltip;
  const bool overOptions = row >= 0 && OptionsRect(row).Contains(x, OptionsRect(row).top + 1);
  tip->visible = overOptions;
  if (overOptions) {
    tip->rect = OptionsRect(row);
    tip->tooltip = L"Playlist options";
  }
  const bool moved = previous.left != tip->rect.left || previous.top != tip->rect.top || previousText != tip->tooltip;
  if (moved && Hot() == tip) RefreshTooltip();
}

bool PlaylistList::OnMessage(UINT message, WPARAM wParam, LPARAM lParam, LRESULT& result)
{
  switch (message) {
  case WM_GETDLGCODE:
    result = DLGC_WANTARROWS;
    return true;
  case WM_LBUTTONDOWN:
  case WM_LBUTTONDBLCLK: {
    SetFocus(hwnd);
    const float x = ToDip(GET_X_LPARAM(lParam)), y = ToDip(GET_Y_LPARAM(lParam));
    const int row = RowAt(y);
    if (row < 0) return true;
    if (OptionsRect(row).Contains(x, y)) {
      pressedOptions = row;
      SetCapture(hwnd);
      Invalidate();
      return true;
    }
    Choose(row);
    dragCandidate = playlists[row];
    dragStart = { GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) };
    SetCapture(hwnd);
    return true;
  }
  case WM_MOUSEMOVE: {
    const float x = ToDip(GET_X_LPARAM(lParam)), y = ToDip(GET_Y_LPARAM(lParam));
    if (dragCandidate && !dragging && (wParam & MK_LBUTTON)) {
      const int dx = std::abs(GET_X_LPARAM(lParam) - dragStart.x), dy = std::abs(GET_Y_LPARAM(lParam) - dragStart.y);
      if (dx >= GetSystemMetrics(SM_CXDRAG) || dy >= GetSystemMetrics(SM_CYDRAG)) {
        dragging = true;
        SetTimer(hwnd, AutoscrollTimer, 60, nullptr);
      }
    }
    if (dragging) {
      lastDragY = y;
      float line = 0;
      const auto insertion = InsertionAt(y, line);
      if (insertion) insertionLine = line;
      Invalidate();
      return true;
    }
    const int row = RowAt(y);
    const int optionsRow = row >= 0 && OptionsRect(row).Contains(x, y) ? row : -1;
    if (row != hotRow || optionsRow != hotOptions) {
      hotRow = row;
      hotOptions = optionsRow;
      Invalidate();
    }
    UpdateTip(row, x);
    return false;
  }
  case WM_MOUSELEAVE:
    if (hotRow >= 0 || hotOptions >= 0) {
      hotRow = hotOptions = -1;
      Invalidate();
    }
    return false;
  case WM_TIMER:
    if (wParam == AutoscrollTimer && dragging) {
      if (lastDragY < AutoscrollEdge) ScrollTo(offset - PlaylistPitch / 2);
      else if (lastDragY > height - AutoscrollEdge) ScrollTo(offset + PlaylistPitch / 2);
      float line = 0;
      const auto insertion = InsertionAt(lastDragY, line);
      if (insertion) insertionLine = line;
      Invalidate();
      return true;
    }
    return false;
  case WM_LBUTTONUP: {
    const float x = ToDip(GET_X_LPARAM(lParam)), y = ToDip(GET_Y_LPARAM(lParam));
    if (pressedOptions >= 0) {
      const int row = pressedOptions;
      pressedOptions = -1;
      ReleaseCapture();
      Invalidate();
      const bool inside = row < static_cast<int>(playlists.size()) && OptionsRect(row).Contains(x, y);
      if (inside && onOptions) {
        const RectF button = OptionsRect(row);
        POINT anchor{ static_cast<LONG>(button.left * Scale()), static_cast<LONG>(button.bottom * Scale()) };
        ClientToScreen(hwnd, &anchor);
        onOptions(playlists[row], anchor);
      }
      return true;
    }
    if (dragging) lastDragY = y;
    dragCandidate = dragging ? dragCandidate : nullptr;
    if (GetCapture() == hwnd) ReleaseCapture();
    return true;
  }
  case WM_CAPTURECHANGED: {
    pressedOptions = -1;
    const bool drop = dragging && GetKeyState(VK_LBUTTON) >= 0 && GetKeyState(VK_ESCAPE) >= 0;
    if (dragging) EndDrag(drop);
    dragCandidate = nullptr;
    return false;
  }
  case WM_KEYDOWN: {
    const auto found = std::find(playlists.begin(), playlists.end(), selected);
    const int index = found == playlists.end() ? -1 : static_cast<int>(found - playlists.begin());
    const int last = static_cast<int>(playlists.size()) - 1;
    const int page = std::max(1, static_cast<int>(height / PlaylistPitch) - 1);
    switch (wParam) {
    case VK_UP: Choose(std::max(0, index - 1)); return true;
    case VK_DOWN: Choose(std::min(last, index + 1)); return true;
    case VK_PRIOR: Choose(std::max(0, index - page)); return true;
    case VK_NEXT: Choose(std::min(last, index + page)); return true;
    case VK_HOME: Choose(0); return true;
    case VK_END: Choose(last); return true;
    case VK_ESCAPE:
      if (dragging) ReleaseCapture();
      return true;
    }
    return false;
  }
  case WM_MOUSEWHEEL:
    ScrollTo(offset - WheelDistance(wParam));
    return true;
  case WM_VSCROLL:
    ScrollTo(ScrollTarget(hwnd, wParam, offset, PlaylistPitch, height, Scale()));
    return true;
  }
  return false;
}

// ===================== Playlist panel =======================

HWND PlaylistPanel::Create(HWND parent)
{
  Panel::Create(parent);
  add = &Add(WidgetType::Icon);
  add->glyph = 0xE710;
  add->tooltip = L"New playlist (Ctrl+N)";
  list.Create(hwnd);
  return hwnd;
}

float PlaylistPanel::NoteHeight() const
{
  return Gfx::Measure(PlaylistNote, Wrapped(), std::max(1.0f, width - 24)).height;
}

// DockPanel: header (Margin 10,5) on top, the note (Margin 12) at the bottom, the list between.
void PlaylistPanel::OnLayout()
{
  add->rect = { width - 10 - 3 - IconWidth, 5 + 3, width - 13, 5 + 3 + IconHeight };
  const float s = Scale();
  const float listBottom = std::max(HeaderHeight, height - 24 - NoteHeight());
  const int top = static_cast<int>(std::lround(HeaderHeight * s));
  list.Place(0, top, static_cast<int>(std::lround(width * s)), static_cast<int>(std::lround(listBottom * s)) - top);
}

void PlaylistPanel::OnPaint(Canvas& c)
{
  const Palette& p = Theme::Current();
  c.Clear(p.surface);
  c.Fill({ 0, 0, width, HeaderHeight }, p.headerBackground);
  c.Fill(c.Snap(RectF{ 0, HeaderHeight - 1, width, HeaderHeight }), p.panelBorder);
  c.Text(L"Playlists", { 10, 5, add->rect.left - 3, HeaderHeight - 6 }, Semibold(16), p.text);
  const float note = NoteHeight();
  c.Text(PlaylistNote, { 12, height - 12 - note, width - 12, height - 12 }, Wrapped(), p.muted);
  DrawWidgets(c);
}

// ===================== File header =======================

HWND FileHeader::Create(HWND parent)
{
  Panel::Create(parent);
  headingTip = &Add(WidgetType::Region);
  add = &Add(WidgetType::Icon);
  add->glyph = 0xE710;
  add->tooltip = L"Add files (Ctrl+O)";
  edit = &Add(WidgetType::Icon);
  edit->glyph = 0xE70F;
  edit->tooltip = L"Edit selected audio files";
  fetch = &Add(WidgetType::Icon);
  fetch->glyph = 0xE72C;
  fetch->tooltip = L"Fetch confident matches for this playlist";
  return hwnd;
}

void FileHeader::SetHeading(const std::wstring& title, const std::wstring& text)
{
  if (title == heading && text == summary) return;
  heading = title;
  summary = text;
  OnLayout();
  Invalidate();
}

void FileHeader::OnLayout()
{
  Widget* buttons[] = { add, edit, fetch };
  const float start = width - 12 - 3 * IconSlot;
  for (int i = 0; i < 3; ++i) {
    const float left = start + i * IconSlot + 3;
    buttons[i]->rect = { left, 8, left + IconWidth, 8 + IconHeight };
  }
  const float summaryWidth = summary.empty() ? 0 : Gfx::Measure(summary, Plain()).width + 1;
  const float summaryLeft = std::max(12.0f, start - 12 - summaryWidth);
  const float headingRight = summary.empty() ? start - 24 : summaryLeft - 12;
  headingTip->rect = { 12, 5, std::max(12.0f, headingRight), Height - 6 };
}

void FileHeader::OnPaint(Canvas& c)
{
  const Palette& p = Theme::Current();
  c.Clear(p.headerBackground);
  c.Fill(c.Snap(RectF{ 0, Height - 1, width, Height }), p.panelBorder);
  const RectF headingRect = headingTip->rect;
  c.Text(heading, headingRect, Semibold(16), p.text);
  if (!summary.empty()) {
    const float start = width - 12 - 3 * IconSlot;
    c.Text(summary, { headingRect.right + 12, 5, start - 12, Height - 6 }, Plain(), p.muted);
  }
  DrawWidgets(c);
}

// ===================== Playback controls =======================

HWND ControlsPanel::Create(HWND parent)
{
  Panel::Create(parent);
  nowPlaying = &Add(WidgetType::Region);
  nowPlaying->tooltip = L"Select the playing file and show its information and lyrics";
  nowPlaying->text = L"No track playing";
  nowPlaying->enabled = false;
  info = &Add(WidgetType::Icon);
  info->glyph = 0xE70D;
  info->tooltip = L"Hide file information";
  position = &Add(WidgetType::Slider);
  position->tooltip = L"Seek within the playing track";
  position->enabled = false;
  auto transport = [this](wchar_t glyph, const wchar_t* tip) {
    Widget& button = Add(WidgetType::Transport);
    button.glyph = glyph;
    button.tooltip = tip;
    return &button;
  };
  previous = transport(0xE892, L"Previous track (Ctrl+Left)");
  back = transport(0xEB9E, L"Back 5 seconds");
  stop = transport(0xE71A, L"Stop");
  play = transport(0xE768, L"Play (Space)");
  forward = transport(0xEB9D, L"Forward 5 seconds");
  next = transport(0xE893, L"Next track (Ctrl+Right)");
  mute = transport(0xE767, L"Mute / restore volume");
  volume = &Add(WidgetType::Slider);
  volume->tooltip = L"Volume";
  mode = &Add(WidgetType::Combo);
  return hwnd;
}

void ControlsPanel::UseSingleFile()
{
  singleFile = true;
  nowPlaying->tooltip.clear();
  for (Widget* widget : { info, previous, next, mode }) widget->visible = false;
  back->tooltip = L"Back 5 seconds (Left)";
  forward->tooltip = L"Forward 5 seconds (Right)";
  mute->tooltip = L"Mute / restore volume (M)";
  volume->tooltip = L"Volume (Up / Down)";
  OnLayout();
  Invalidate();
}

void ControlsPanel::SetNowPlaying(const std::wstring& text, bool enabled)
{
  if (text == nowPlaying->text && enabled == nowPlaying->enabled) return;
  nowPlaying->text = text;
  nowPlaying->enabled = enabled;
  Invalidate();
}

void ControlsPanel::SetState(const std::wstring& text)
{
  if (text == state) return;
  state = text;
  OnLayout();
  Invalidate();
}

void ControlsPanel::SetTime(const std::wstring& text)
{
  if (text == time) return;
  time = text;
  Invalidate();
}

void ControlsPanel::SetVolumeText(const std::wstring& text)
{
  if (text == volumeText) return;
  volumeText = text;
  Invalidate();
}

/*****************************************************************************
 * ControlsPanel::OnLayout
 *
 * Border Padding 10,8 under a 1 DIP top border; three rows 4 DIPs apart:
 * the now-playing line (18), the seek row (Slider MinHeight 24) and the
 * transport row (TransportButton 34 x 30 with a 3 DIP margin).
 *
 *****************************************************************************/
void ControlsPanel::OnLayout()
{
  const float left = 10, right = width - 10;
  const float row1 = 9, row2 = row1 + 18 + 4, row3 = row2 + 24 + 4;
  if (singleFile) {
    // As the panel narrows the volume loses its percentage, then its slider,
    // and the seek bar its time.
    const float stateText = state.empty() ? 0 : Gfx::Measure(state, Plain()).width + 1;
    stateRect = { std::max(left, right - stateText), row1, right, row1 + 18 };
    nowPlaying->rect = { left, row1, std::max(left, stateRect.left - 12), row1 + 18 };
    timeShown = right - left >= 260;
    timeRect = { right - 130, row2, right, row2 + 24 };
    position->rect = { left, row2, timeShown ? timeRect.left - 10 : std::max(left, right), row2 + 24 };
    float x = left;
    for (Widget* button : { back, stop, play, forward }) {
      button->rect = { x + 3, row3 + 3, x + 3 + IconWidth, row3 + 3 + IconHeight };
      x += IconSlot;
    }
    const float room = right - x - IconSlot;
    volume->visible = room >= 85;
    volumeTextShown = room >= 85 + 35;
    const float volumeRight = volumeTextShown ? right - 35 : right;
    volumeTextRect = { volumeRight, row3, right, row3 + 36 };
    volume->rect = { volumeRight - 85, row3 + 6, volumeRight, row3 + 30 };
    const float muteRight = volume->visible ? volume->rect.left - 3 : right;
    mute->visible = muteRight - IconWidth >= x;
    mute->rect = { muteRight - IconWidth, row3 + 3, muteRight, row3 + 33 };
    return;
  }
  info->rect = { right - IconWidth, row1, right, row1 + 18 };
  const float stateWidth = state.empty() ? 0 : Gfx::Measure(state, Plain()).width + 1;
  stateRect = { info->rect.left - 8 - stateWidth, row1, info->rect.left - 8, row1 + 18 };
  nowPlaying->rect = { left, row1, std::max(left, stateRect.left - 12), row1 + 18 };
  timeRect = { right - 130, row2, right, row2 + 24 };
  position->rect = { left, row2, std::max(left, timeRect.left - 10), row2 + 24 };
  Widget* transports[] = { previous, back, stop, play, forward, next };
  for (int i = 0; i < 6; ++i) {
    const float x = left + i * IconSlot + 3;
    transports[i]->rect = { x, row3 + 3, x + IconWidth, row3 + 3 + IconHeight };
  }
  mode->rect = { right - 136, row3 + 3, right, row3 + 33 };
  volumeTextRect = { mode->rect.left - 8 - 35, row3, mode->rect.left - 8, row3 + 36 };
  volume->rect = { volumeTextRect.left - 85, row3 + 6, volumeTextRect.left, row3 + 30 };
  mute->rect = { volume->rect.left - 3 - IconWidth, row3 + 3, volume->rect.left - 3, row3 + 33 };
}

void ControlsPanel::OnPaint(Canvas& c)
{
  const Palette& p = Theme::Current();
  c.Clear(p.headerBackground);
  c.Fill(c.Snap(RectF{ 0, 0, width, 1 }), p.panelBorder);
  c.Text(nowPlaying->text, nowPlaying->rect, Semibold(), p.text, nowPlaying->enabled || singleFile ? 1.0f : 0.4f);
  c.Text(state, stateRect, Plain(), p.muted);
  TextStyle mono = Plain();
  mono.font = TextFont::Mono;
  mono.align = DWRITE_TEXT_ALIGNMENT_TRAILING;
  if (timeShown) c.Text(time, timeRect, mono, p.text);
  TextStyle percent = Plain();
  percent.align = DWRITE_TEXT_ALIGNMENT_TRAILING;
  if (volumeTextShown) c.Text(volumeText, volumeTextRect, percent, p.text);
  DrawWidgets(c);
}

bool ControlsPanel::OnMessage(UINT message, WPARAM, LPARAM lParam, LRESULT& result)
{
  switch (message) {
  case WM_SETCURSOR: {
    POINT point;
    GetCursorPos(&point);
    ScreenToClient(hwnd, &point);
    const bool overLink = nowPlaying->enabled && nowPlaying->rect.Contains(ToDip(point.x), ToDip(point.y));
    if (LOWORD(lParam) != HTCLIENT || !overLink) return false;
    SetCursor(LoadCursorW(nullptr, IDC_HAND));
    result = TRUE;
    return true;
  }
  case WM_LBUTTONDOWN: {
    const bool overLink = nowPlaying->enabled && nowPlaying->rect.Contains(ToDip(GET_X_LPARAM(lParam)), ToDip(GET_Y_LPARAM(lParam)));
    if (!overLink) return false;
    nowPlayingPressed = true;
    SetCapture(hwnd);
    return true;
  }
  case WM_LBUTTONUP: {
    if (!nowPlayingPressed) return false;
    nowPlayingPressed = false;
    ReleaseCapture();
    const bool inside = nowPlaying->enabled && nowPlaying->rect.Contains(ToDip(GET_X_LPARAM(lParam)), ToDip(GET_Y_LPARAM(lParam)));
    if (inside && onNowPlaying) onNowPlaying();
    return true;
  }
  case WM_CAPTURECHANGED:
    nowPlayingPressed = false;
    return false;
  }
  return false;
}

// ===================== Lyrics =======================

// Milliseconds before lyrics scrolled by finger follow the song again.
constexpr ULONGLONG FingerHold = 4000;

HWND LyricsList::Create(HWND parent)
{
  Panel::Create(parent, WS_CHILD | WS_VSCROLL | WS_CLIPSIBLINGS);
  tip = &Add(WidgetType::Region);
  Theme::StyleScrollbars(hwnd);
  return hwnd;
}

void LyricsList::ThemeChanged()
{
  Theme::StyleScrollbars(hwnd);
  Panel::ThemeChanged();
}

void LyricsList::SetDocument(const LyricsDocument* value)
{
  document = value;
  current = -1;
  offset = 0;
  heldUntil = 0;
  measuredWidth = -1;
  tip->tooltip = document ? document->source : std::wstring();
  RefreshTooltip();
  Measure();
  UpdateScroll();
  Invalidate();
}

float LyricsList::ViewWidth() const
{
  return std::max(1.0f, width - 10);
}

// ListBoxItem Padding 5,5 around a wrapped TextBlock with MinHeight 18;
// the current line is bold, so it is measured bold.
void LyricsList::Measure()
{
  tops.assign(1, 0.0f);
  if (!document) return;
  measuredWidth = ViewWidth();
  TextStyle normal = Wrapped();
  TextStyle bold = normal;
  bold.bold = true;
  const float lineHeight = Gfx::LineHeight(normal);
  float y = 0;
  for (size_t i = 0; i < document->lines.size(); ++i) {
    const std::wstring& text = document->lines[i].text;
    const float measured = text.empty() ? lineHeight
                                        : Gfx::Measure(text, static_cast<int>(i) == current ? bold : normal, measuredWidth).height;
    y += std::max(18.0f, measured) + 10;
    tops.push_back(y);
  }
}

void LyricsList::SetCurrent(int index)
{
  if (index == current) return;
  current = index;
  Measure();
  UpdateScroll();
  if (GetTickCount64() >= heldUntil) CenterCurrent();
  Invalidate();
}

// The lyrics stay where a finger puts them until a while after it is lifted.
void LyricsList::OnFinger(float distance, bool end)
{
  heldUntil = end ? GetTickCount64() + FingerHold : ULLONG_MAX;
  ScrollTo(offset - distance);
}

void LyricsList::CenterCurrent()
{
  if (!document || current < 0 || current + 1 >= static_cast<int>(tops.size())) return;
  const float center = (tops[current] + tops[current + 1]) / 2;
  ScrollTo(center - height / 2);
}

void LyricsList::OnLayout()
{
  tip->rect = { 0, 0, width, height };
  if (ViewWidth() != measuredWidth) Measure();
  UpdateScroll();
  CenterCurrent();
}

void LyricsList::UpdateScroll()
{
  if (!hwnd) return;
  const float content = tops.empty() ? 0 : tops.back();
  offset = std::clamp(offset, 0.0f, std::max(0.0f, content - height));
  SetScroll(hwnd, content, height, offset, Scale());
}

void LyricsList::ScrollTo(float value)
{
  const float content = tops.empty() ? 0 : tops.back();
  const float clamped = std::clamp(value, 0.0f, std::max(0.0f, content - height));
  if (clamped == offset) return;
  offset = clamped;
  UpdateScroll();
  Invalidate();
}

void LyricsList::OnPaint(Canvas& c)
{
  const Palette& p = Theme::Current();
  c.Clear(p.surface);
  if (!document) return;
  TextStyle normal = Wrapped();
  TextStyle bold = normal;
  bold.bold = true;
  const auto first = std::upper_bound(tops.begin(), tops.end(), offset);
  int i = std::max(0, static_cast<int>(first - tops.begin()) - 1);
  for (; i < static_cast<int>(document->lines.size()) && i + 1 < static_cast<int>(tops.size()); ++i) {
    const float top = tops[i] - offset;
    if (top >= height) break;
    const bool isCurrent = i == current;
    c.Text(document->lines[i].text, { 5, top + 5, 5 + measuredWidth, tops[i + 1] - offset - 5 }, isCurrent ? bold : normal,
      isCurrent ? p.accentText : p.text);
  }
}

bool LyricsList::OnMessage(UINT message, WPARAM wParam, LPARAM, LRESULT&)
{
  switch (message) {
  case WM_MOUSEWHEEL:
    ScrollTo(offset - WheelDistance(wParam));
    return true;
  case WM_VSCROLL:
    ScrollTo(ScrollTarget(hwnd, wParam, offset, 16, height, Scale()));
    return true;
  }
  return false;
}

// ===================== Information details =======================

namespace {

std::wstring Megabytes(long long bytes)
{
  wchar_t buffer[64]{};
  swprintf_s(buffer, L"%.2f", static_cast<double>(bytes) / 1024.0 / 1024.0);
  std::wstring text = buffer;
  while (!text.empty() && text.back() == L'0') text.pop_back();
  if (!text.empty() && text.back() == L'.') text.pop_back();
  return text;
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

} // namespace

TrackInfo Describe(const Track& track)
{
  TrackInfo info;
  info.title = IsBlank(track.title) ? track.FileName() : track.title;
  info.artistAlbum = Join({ IsBlank(track.artist) ? L"" : track.artist, IsBlank(track.album) ? L"" : track.album }, L"  /  ");
  const std::wstring channels = track.channels <= 0 ? L""
    : track.channels == 2 ? L"Stereo (2 channels)" : std::to_wstring(track.channels) + L" channel";
  info.format = Join({ track.Format(), track.sampleRate > 0 ? FormatThousands(static_cast<uint64_t>(track.sampleRate)) + L" Hz" : L"",
    channels, track.bitsPerSample > 0 ? std::to_wstring(track.bitsPerSample) + L"-bit" : L"", track.DurationText(),
    Megabytes(track.size) + L" MB" }, L"   |   ");
  info.path = track.filePath;
  info.issue = track.issue;
  return info;
}

HWND DetailsPanel::Create(HWND parent)
{
  Panel::Create(parent);
  titleTip = &Add(WidgetType::Region);
  artistTip = &Add(WidgetType::Region);
  formatTip = &Add(WidgetType::Region);
  pathTip = &Add(WidgetType::Region);
  lyrics.Create(hwnd);
  return hwnd;
}

void DetailsPanel::SetInfo(TrackInfo value)
{
  info = std::move(value);
  titleTip->tooltip = info.title;
  artistTip->tooltip = info.artistAlbum;
  formatTip->tooltip = info.format;
  pathTip->tooltip = info.path;
  RefreshTooltip();
  OnLayout();
  Invalidate();
}

void DetailsPanel::SetCover(std::shared_ptr<const ImageFrame> image)
{
  cover = std::move(image);
  coverImage.reset();
  OnLayout();
  Invalidate();
}

void DetailsPanel::SetArrangement(bool besideLines, bool visible)
{
  beside = besideLines;
  lyricsVisible = visible;
  OnLayout();
  Invalidate();
}

float DetailsPanel::MetadataWidth(float panelWidth) const
{
  const float content = std::max(0.0f, panelWidth - 2 * Padding);
  if (!beside || !lyricsVisible) return content;
  return std::min(content, std::max(MetadataPreferred, content / 2));
}

namespace {

// The four InfoLines: title (19 semibold), artist/album (MinHeight 18, 4
// above), format (10 above) and path (MinHeight 18, 7 above).
float LinesHeight()
{
  return Gfx::LineHeight(Semibold(19)) + 4 + std::max(18.0f, Gfx::LineHeight(Plain())) + 10 + Gfx::LineHeight(Plain()) + 7 +
         std::max(18.0f, Gfx::LineHeight(Plain()));
}

} // namespace

// An empty WPF TextBlock still measures one line, so the issue row always
// reserves at least that much.
float DetailsPanel::MetadataHeight(float panelWidth) const
{
  const float issue = info.issue.empty() ? Gfx::LineHeight(Plain())
                                         : Gfx::Measure(info.issue, Wrapped(), std::max(1.0f, MetadataWidth(panelWidth))).height;
  return LinesHeight() + 5 + issue;
}

void DetailsPanel::OnLayout()
{
  const float lines = LinesHeight();
  const float coverSize = cover ? lines + 14 : 0;
  const float left = 14 + coverSize;
  const float right = std::max(left, 14 + MetadataWidth(width));
  const float title = Gfx::LineHeight(Semibold(19));
  const float line = Gfx::LineHeight(Plain());
  float y = 14;
  titleTip->rect = { left, y, right, y + title };
  y += title + 4;
  artistTip->rect = { left, y, right, y + std::max(18.0f, line) };
  y += std::max(18.0f, line) + 10;
  formatTip->rect = { left, y, right, y + line };
  y += line + 7;
  pathTip->rect = { left, y, right, y + std::max(18.0f, line) };

  const float s = Scale();
  if (!lyricsVisible) {
    ShowWindow(lyrics.Handle(), SW_HIDE);
    return;
  }
  const float content = std::max(0.0f, width - 28);
  const float metadata = MetadataHeight(width);
  const float lyricsHeight = std::max(100.0f, height - 34 - (beside ? 0 : metadata + 12));
  const RectF area = beside ? RectF{ Padding + MetadataWidth(width) + ColumnGap, 14, 14 + content, 14 + lyricsHeight }
                            : RectF{ 14, 14 + metadata + 12, 14 + content, 14 + metadata + 12 + lyricsHeight };
  const int x = static_cast<int>(std::lround(area.left * s)), top = static_cast<int>(std::lround(area.top * s));
  lyrics.Place(x, top, static_cast<int>(std::lround(area.right * s)) - x, static_cast<int>(std::lround(area.bottom * s)) - top);
  ShowWindow(lyrics.Handle(), SW_SHOWNA);
}

void DetailsPanel::OnPaint(Canvas& c)
{
  const Palette& p = Theme::Current();
  c.Clear(p.surface);
  if (cover) {
    const float size = LinesHeight();
    const RectF frame = c.Snap(RectF{ 14, 14, 14 + size, 14 + size });
    c.Fill(frame, p.headerBackground);
    if (!coverImage || coverImage->generation != c.Generation()) coverImage = c.Upload(*cover);
    if (coverImage && coverImage->width > 0 && coverImage->height > 0) {
      // Stretch="UniformToFill": cover the square and crop the overflow.
      const float scale = std::max(size / coverImage->width, size / coverImage->height);
      const float w = coverImage->width * scale, h = coverImage->height * scale;
      const float cx = (frame.left + frame.right) / 2, cy = (frame.top + frame.bottom) / 2;
      c.PushClip(frame);
      c.DrawImage(*coverImage, { cx - w / 2, cy - h / 2, cx + w / 2, cy + h / 2 }, true);
      c.PopClip();
    }
  }
  c.Text(info.title, titleTip->rect, Semibold(19), p.text);
  c.Text(info.artistAlbum, artistTip->rect, Plain(), p.muted);
  c.Text(info.format, formatTip->rect, Plain(), p.text);
  c.Text(info.path, pathTip->rect, Plain(), p.muted);
  if (!info.issue.empty()) {
    const float top = 14 + LinesHeight() + 5;
    c.Text(info.issue, { 14, top, 14 + MetadataWidth(width), height }, Wrapped(), p.error);
  }
}

} // namespace wplayer
