/************************************************************************
 *
 *  WPlayer - File table
 *
 *  FILE:      filetable.cpp
 *
 *  PURPOSE:   Painting, column sizing, sorting, selection, keyboard and
 *             mouse handling for the playlist file table. Sorting follows
 *             WPF's DataGrid: a header click sorts ascending, the next one
 *             descending, with a stable culture-aware comparison; the
 *             Length column sorts by duration.
 *
 *  Update:    2026.11 Native Win32 port (2.0.0)
 *
 ************************************************************************/

#include "filetable.h"

#include <shellapi.h>
#include <windowsx.h>

#include <algorithm>
#include <cmath>

namespace wplayer {

namespace {

constexpr float RowHeight = 36;
constexpr float CellPadding = 8;
constexpr float EdgeGrip = 4;
constexpr float AutoscrollEdge = 24;
constexpr UINT_PTR AutoscrollTimer = 1;
const wchar_t RemoveTip[] = L"Remove from playlist (does not delete the file)";

int CompareText(const std::wstring& a, const std::wstring& b)
{
  const int result = CompareStringEx(LOCALE_NAME_USER_DEFAULT, 0, a.c_str(), static_cast<int>(a.size()),
    b.c_str(), static_cast<int>(b.size()), nullptr, nullptr, 0);
  return result == 0 ? a.compare(b) : result - CSTR_EQUAL;
}

} // namespace

HWND FileTable::Create(HWND parent, std::vector<TableColumn> definition, bool canReorder)
{
  columns = std::move(definition);
  reorderable = canReorder;
  Panel::Create(parent, WS_CHILD | WS_VISIBLE | WS_TABSTOP | WS_VSCROLL | WS_CLIPSIBLINGS, WS_EX_ACCEPTFILES);
  rowTip = &Add(WidgetType::Region);
  rowTip->visible = false;
  Theme::StyleScrollbars(hwnd);
  UpdateScroll();
  return hwnd;
}

void FileTable::ThemeChanged()
{
  Theme::StyleScrollbars(hwnd);
  Panel::ThemeChanged();
}

void FileTable::SetEmptyText(std::wstring text)
{
  emptyText = std::move(text);
  Invalidate();
}

// ===== Rows and selection =====

void FileTable::SetTracks(std::vector<TrackPtr> list)
{
  tracks = std::move(list);
  std::erase_if(selection, [&](const TrackPtr& t) { return std::find(tracks.begin(), tracks.end(), t) == tracks.end(); });
  const bool primaryKept = primary && std::find(tracks.begin(), tracks.end(), primary) != tracks.end();
  if (!primaryKept) primary = selection.empty() ? nullptr : selection.front();
  dragCandidate = nullptr;
  pendingSingle = nullptr;
  Sort();
  focusRow = std::clamp(focusRow, -1, static_cast<int>(rows.size()) - 1);
  anchorRow = std::clamp(anchorRow, -1, static_cast<int>(rows.size()) - 1);
  UpdateScroll();
  Invalidate();
}

void FileTable::Refresh()
{
  Sort();
  Invalidate();
}

std::vector<TrackPtr> FileTable::Selected() const
{
  std::vector<TrackPtr> result;
  for (const auto& row : rows) {
    if (IsSelected(row)) result.push_back(row);
  }
  return result;
}

bool FileTable::IsSelected(const TrackPtr& track) const
{
  return std::find(selection.begin(), selection.end(), track) != selection.end();
}

void FileTable::Select(const TrackPtr& track)
{
  if (track) SetSelection({ track }, track);
  else SetSelection({}, nullptr);
}

void FileTable::SetSelection(const std::vector<TrackPtr>& list, const TrackPtr& primaryTrack)
{
  selection.clear();
  for (const auto& track : list) {
    if (std::find(tracks.begin(), tracks.end(), track) != tracks.end()) selection.push_back(track);
  }
  primary = primaryTrack && IsSelected(primaryTrack) ? primaryTrack : selection.empty() ? nullptr : selection.front();
  const auto found = std::find(rows.begin(), rows.end(), primary);
  focusRow = found == rows.end() ? -1 : static_cast<int>(found - rows.begin());
  anchorRow = focusRow;
  Invalidate();
  Changed();
}

void FileTable::Changed()
{
  if (onSelectionChanged) onSelectionChanged();
}

void FileTable::ClickRow(int row, bool control, bool shift)
{
  const TrackPtr track = rows[row];
  if (shift && anchorRow >= 0) {
    SelectRange(anchorRow, row, control);
    focusRow = row;
  }
  else if (control) {
    const auto found = std::find(selection.begin(), selection.end(), track);
    if (found != selection.end()) {
      selection.erase(found);
      if (primary == track) primary = selection.empty() ? nullptr : selection.front();
    }
    else {
      selection.push_back(track);
      if (!primary) primary = track;
    }
    focusRow = anchorRow = row;
  }
  else {
    selection.assign(1, track);
    primary = track;
    focusRow = anchorRow = row;
  }
  Invalidate();
  Changed();
}

void FileTable::SelectRange(int from, int to, bool keepExisting)
{
  if (!keepExisting) selection.clear();
  const int low = std::min(from, to), high = std::max(from, to);
  for (int i = low; i <= high; ++i) {
    if (!IsSelected(rows[i])) selection.push_back(rows[i]);
  }
  primary = rows[from];
}

void FileTable::MoveFocus(int row, bool shift, bool control)
{
  if (rows.empty()) return;
  row = std::clamp(row, 0, static_cast<int>(rows.size()) - 1);
  if (shift && anchorRow >= 0) {
    SelectRange(anchorRow, row, false);
    focusRow = row;
    Invalidate();
    Changed();
  }
  else if (control) {
    focusRow = row;
    Invalidate();
  }
  else {
    ClickRow(row, false, false);
  }
  ScrollRowIntoView(row);
}

// ===== Sorting =====

void FileTable::ClearSort()
{
  sortColumn = -1;
  sortDescending = false;
  Sort();
  Invalidate();
}

void FileTable::Sort()
{
  rows = tracks;
  if (sortColumn >= 0) {
    const ColumnKey key = columns[sortColumn].key;
    const bool descending = sortDescending;
    std::stable_sort(rows.begin(), rows.end(), [&](const TrackPtr& a, const TrackPtr& b) {
      int order = 0;
      if (key == ColumnKey::Duration) order = a->durationSeconds < b->durationSeconds ? -1 : a->durationSeconds > b->durationSeconds ? 1 : 0;
      else order = CompareText(CellText(*a, key), CellText(*b, key));
      return descending ? order > 0 : order < 0;
    });
  }
  const auto found = std::find(rows.begin(), rows.end(), primary);
  if (primary && found != rows.end()) focusRow = anchorRow = static_cast<int>(found - rows.begin());
}

std::wstring FileTable::CellText(const Track& track, ColumnKey key) const
{
  switch (key) {
  case ColumnKey::Sequence: return std::to_wstring(track.sequence);
  case ColumnKey::FileName: return track.FileName();
  case ColumnKey::Title: return track.title;
  case ColumnKey::Artist: return track.artist;
  case ColumnKey::Duration: return track.DurationText();
  case ColumnKey::Album: return track.album;
  case ColumnKey::Format: return track.Format();
  default: return {};
  }
}

// ===== Geometry and scrolling =====

float FileTable::HeaderHeight() const
{
  return 36;
}

void FileTable::LayoutColumns()
{
  float fixed = 0, stars = 0;
  for (const auto& column : columns) {
    if (column.resized) fixed += *column.resized;
    else if (column.star > 0) stars += column.star;
    else fixed += column.width;
  }
  const float remaining = std::max(0.0f, width - fixed);
  for (auto& column : columns) {
    if (column.resized) column.actual = *column.resized;
    else if (column.star > 0) column.actual = std::max(column.minimum, remaining * column.star / stars);
    else column.actual = column.width;
  }
}

void FileTable::OnLayout()
{
  LayoutColumns();
  UpdateScroll();
}

void FileTable::UpdateScroll()
{
  if (!hwnd) return;
  const float view = std::max(0.0f, height - HeaderHeight());
  const float content = RowHeight * static_cast<float>(rows.size());
  offset = std::clamp(offset, 0.0f, std::max(0.0f, content - view));
  const float s = Scale();
  SCROLLINFO info{ sizeof(info), SIF_RANGE | SIF_PAGE | SIF_POS };
  info.nMin = 0;
  info.nMax = static_cast<int>(std::ceil(content * s)) - 1;
  info.nPage = static_cast<UINT>(view * s);
  info.nPos = static_cast<int>(offset * s);
  const bool needed = content > view + 0.5f;
  ShowScrollBar(hwnd, SB_VERT, needed);
  if (needed) SetScrollInfo(hwnd, SB_VERT, &info, TRUE);
}

void FileTable::ScrollTo(float value)
{
  const float view = std::max(0.0f, height - HeaderHeight());
  const float content = RowHeight * static_cast<float>(rows.size());
  const float clamped = std::clamp(value, 0.0f, std::max(0.0f, content - view));
  if (clamped == offset) return;
  offset = clamped;
  UpdateScroll();
  Invalidate();
}

void FileTable::ScrollRowIntoView(int row)
{
  if (row < 0) return;
  const float view = height - HeaderHeight();
  const float top = row * RowHeight;
  if (top < offset) ScrollTo(top);
  else if (top + RowHeight > offset + view) ScrollTo(top + RowHeight - view);
}

void FileTable::ScrollIntoView(const TrackPtr& track)
{
  const auto found = std::find(rows.begin(), rows.end(), track);
  if (found != rows.end()) ScrollRowIntoView(static_cast<int>(found - rows.begin()));
}

int FileTable::RowAt(float y) const
{
  if (y < HeaderHeight()) return -1;
  const int row = static_cast<int>(std::floor((y - HeaderHeight() + offset) / RowHeight));
  return row >= 0 && row < static_cast<int>(rows.size()) ? row : -1;
}

int FileTable::ColumnAt(float x) const
{
  float left = 0;
  for (size_t i = 0; i < columns.size(); ++i) {
    if (x >= left && x < left + columns[i].actual) return static_cast<int>(i);
    left += columns[i].actual;
  }
  return -1;
}

int FileTable::ResizeEdgeAt(float x, float y) const
{
  if (y < 0 || y >= HeaderHeight()) return -1;
  float right = 0;
  for (size_t i = 0; i < columns.size(); ++i) {
    right += columns[i].actual;
    if (columns[i].key != ColumnKey::Remove && std::abs(x - right) <= EdgeGrip) return static_cast<int>(i);
  }
  return -1;
}

RectF FileTable::RemoveRect(int row) const
{
  float left = 0;
  for (const auto& column : columns) {
    if (column.key == ColumnKey::Remove) {
      const float top = HeaderHeight() + row * RowHeight - offset;
      const float cx = left + column.actual / 2, cy = top + RowHeight / 2;
      return { cx - 15, cy - 14, cx + 15, cy + 14 };
    }
    left += column.actual;
  }
  return {};
}

// ===== Painting =====

void FileTable::OnPaint(Canvas& c)
{
  const Palette& p = Theme::Current();
  c.Clear(p.surface);
  const float header = HeaderHeight();
  TextStyle cell;
  TextStyle playing = cell;
  playing.bold = true;
  TextStyle icon;
  icon.font = TextFont::Icon;
  icon.size = 16;
  icon.align = DWRITE_TEXT_ALIGNMENT_CENTER;
  icon.ellipsis = false;

  c.PushClip({ 0, header, width, height });
  const int first = static_cast<int>(offset / RowHeight);
  for (int i = std::max(0, first); i < static_cast<int>(rows.size()); ++i) {
    const float top = header + i * RowHeight - offset;
    if (top >= height) break;
    const Track& track = *rows[i];
    const RectF row{ 0, top, width, top + RowHeight };
    if (IsSelected(rows[i])) c.Fill(row, p.selection);
    c.Fill({ 0, row.bottom - 1, width, row.bottom }, p.gridLine);
    const Rgba foreground = track.isPlaying ? p.accentText : p.text;
    float left = 0;
    for (const auto& column : columns) {
      const RectF box{ left, top, left + column.actual, row.bottom - 1 };
      left += column.actual;
      if (column.key == ColumnKey::Remove) {
        const RectF button = RemoveRect(i);
        const bool hotButton = hotRemove == i;
        const float face = pressedRemove == i && hotButton ? 0.75f : 1.0f;
        if (hotButton) c.FillRound(c.Snap(button), 3, p.controlHover, face);
        c.Text(L"\xE74D", button, icon, p.text, face);
        continue;
      }
      c.Text(CellText(track, column.key), box.Inset(CellPadding, 0, CellPadding, 0), track.isPlaying ? playing : cell, foreground);
    }
  }
  if (insertionLine) c.Line(2, *insertionLine, width - 2, *insertionLine, p.accentText, 2);
  c.PopClip();

  c.Fill({ 0, 0, width, header }, p.headerBackground);
  c.Fill({ 0, header - 1, width, header }, p.panelBorder);
  TextStyle heading;
  heading.semibold = true;
  TextStyle arrow = icon;
  arrow.size = 8;
  float left = 0;
  for (size_t i = 0; i < columns.size(); ++i) {
    const auto& column = columns[i];
    const RectF box{ left, 0, left + column.actual, header - 1 };
    left += column.actual;
    if (pressedHeader == static_cast<int>(i)) c.Fill(box, p.controlHover);
    if (column.header.empty()) continue;
    const bool sorted = sortColumn == static_cast<int>(i);
    c.Text(column.header, box.Inset(10, 0, sorted ? 22.0f : 10.0f, 0), heading, p.text);
    if (sorted) {
      const float textWidth = std::min(box.Width() - 32, Gfx::Measure(column.header, heading).width);
      const float x = box.left + 10 + textWidth + 6;
      c.Text(sortDescending ? L"\xE70D" : L"\xE70E", { x, box.top, x + 10, box.bottom }, arrow, p.muted);
    }
  }

  if (tracks.empty() && !emptyText.empty()) {
    TextStyle note;
    note.align = DWRITE_TEXT_ALIGNMENT_CENTER;
    note.wrap = true;
    note.ellipsis = false;
    c.Text(emptyText, { 0, header, width, height }, note, p.muted);
  }
  DrawWidgets(c);
}

// ===== Dragging =====

std::optional<int> FileTable::InsertionAt(float y, float& lineY) const
{
  if (y < HeaderHeight()) return std::nullopt;
  const int row = RowAt(y);
  if (row < 0) {
    lineY = height - 2;
    return static_cast<int>(tracks.size());
  }
  const float top = HeaderHeight() + row * RowHeight - offset;
  const bool after = y - top > RowHeight / 2;
  lineY = after ? top + RowHeight : top;
  const auto found = std::find(tracks.begin(), tracks.end(), rows[row]);
  return static_cast<int>(found - tracks.begin()) + (after ? 1 : 0);
}

void FileTable::EndDrag(bool drop, float y)
{
  const bool wasDragging = dragging;
  dragging = false;
  dragCandidate = nullptr;
  insertionLine.reset();
  KillTimer(hwnd, AutoscrollTimer);
  Invalidate();
  if (!wasDragging || !drop) return;
  float line = 0;
  const auto insertion = InsertionAt(y, line);
  const auto moving = Selected();
  if (insertion && !moving.empty() && onReorder) onReorder(moving, *insertion);
}

void FileTable::UpdateRowTip(int row, float x)
{
  const RectF previous = rowTip->rect;
  const std::wstring previousText = rowTip->tooltip;
  if (row < 0) {
    rowTip->visible = false;
  }
  else {
    const RectF button = RemoveRect(row);
    const bool onButton = button.Width() > 0 && x >= button.left && x < button.right;
    const float top = HeaderHeight() + row * RowHeight - offset;
    rowTip->visible = true;
    rowTip->rect = onButton ? button : RectF{ 0, top, width, top + RowHeight };
    rowTip->tooltip = onButton ? RemoveTip : rows[row]->filePath;
  }
  const bool moved = previous.left != rowTip->rect.left || previous.top != rowTip->rect.top || previousText != rowTip->tooltip;
  if (moved && Hot() == rowTip) RefreshTooltip();
}

// ===== Input =====

bool FileTable::OnMessage(UINT message, WPARAM wParam, LPARAM lParam, LRESULT& result)
{
  switch (message) {
  case WM_GETDLGCODE:
    result = DLGC_WANTARROWS;
    return true;
  case WM_SETCURSOR: {
    POINT point;
    GetCursorPos(&point);
    ScreenToClient(hwnd, &point);
    const bool edge = resizing >= 0 || ResizeEdgeAt(ToDip(point.x), ToDip(point.y)) >= 0;
    if (LOWORD(lParam) == HTCLIENT && edge) {
      SetCursor(LoadCursorW(nullptr, IDC_SIZEWE));
      result = TRUE;
      return true;
    }
    return false;
  }
  case WM_LBUTTONDOWN:
  case WM_LBUTTONDBLCLK: {
    SetFocus(hwnd);
    const float x = ToDip(GET_X_LPARAM(lParam)), y = ToDip(GET_Y_LPARAM(lParam));
    const bool control = (wParam & MK_CONTROL) != 0, shift = (wParam & MK_SHIFT) != 0;
    const int edge = ResizeEdgeAt(x, y);
    if (edge >= 0) {
      resizing = edge;
      resizeStart = x;
      resizeOrigin = columns[edge].actual;
      SetCapture(hwnd);
      return true;
    }
    if (y < HeaderHeight()) {
      const int column = ColumnAt(x);
      if (column >= 0 && columns[column].sortable && !columns[column].header.empty()) {
        pressedHeader = column;
        SetCapture(hwnd);
        Invalidate();
      }
      return true;
    }
    const int row = RowAt(y);
    if (row < 0) return true;
    const bool onButton = RemoveRect(row).Contains(x, y);
    if (onButton) {
      pressedRemove = row;
      SetCapture(hwnd);
      Invalidate();
      return true;
    }
    if (message == WM_LBUTTONDBLCLK && !control && !shift) {
      if (onActivate) onActivate(rows[row]);
      return true;
    }
    pendingSingle = nullptr;
    dragCandidate = nullptr;
    const bool plain = !control && !shift && GetKeyState(VK_MENU) >= 0;
    if (plain && IsSelected(rows[row]) && selection.size() > 1) pendingSingle = rows[row];
    else ClickRow(row, control, shift);
    if (plain && reorderable) {
      dragCandidate = rows[row];
      dragStart = { GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) };
    }
    SetCapture(hwnd);
    return true;
  }
  case WM_MOUSEMOVE: {
    const float x = ToDip(GET_X_LPARAM(lParam)), y = ToDip(GET_Y_LPARAM(lParam));
    if (resizing >= 0) {
      TableColumn& column = columns[resizing];
      column.resized = std::max(std::max(column.minimum, 20.0f), resizeOrigin + x - resizeStart);
      LayoutColumns();
      Invalidate();
      return true;
    }
    if (dragCandidate && !dragging && (wParam & MK_LBUTTON)) {
      const int dx = std::abs(GET_X_LPARAM(lParam) - dragStart.x), dy = std::abs(GET_Y_LPARAM(lParam) - dragStart.y);
      if (dx >= GetSystemMetrics(SM_CXDRAG) || dy >= GetSystemMetrics(SM_CYDRAG)) {
        dragging = true;
        pendingSingle = nullptr;
        SetTimer(hwnd, AutoscrollTimer, 60, nullptr);
      }
    }
    if (dragging) {
      lastDragY = y;
      float line = 0;
      const auto insertion = InsertionAt(y, line);
      if (insertion) insertionLine = line;
      else insertionLine.reset();
      SetCursor(LoadCursorW(nullptr, insertion ? IDC_ARROW : IDC_NO));
      Invalidate();
      return true;
    }
    const int row = RowAt(y);
    const int hover = row >= 0 && RemoveRect(row).Contains(x, y) ? row : -1;
    if (hover != hotRemove) {
      hotRemove = hover;
      Invalidate();
    }
    UpdateRowTip(row, x);
    return false;
  }
  case WM_MOUSELEAVE:
    if (hotRemove >= 0) {
      hotRemove = -1;
      Invalidate();
    }
    return false;
  case WM_TIMER:
    if (wParam == AutoscrollTimer && dragging) {
      if (lastDragY >= HeaderHeight() && lastDragY < HeaderHeight() + AutoscrollEdge) ScrollTo(offset - RowHeight);
      else if (lastDragY > height - AutoscrollEdge) ScrollTo(offset + RowHeight);
      float line = 0;
      const auto insertion = InsertionAt(lastDragY, line);
      if (insertion) insertionLine = line;
      Invalidate();
      return true;
    }
    return false;
  case WM_LBUTTONUP: {
    const float x = ToDip(GET_X_LPARAM(lParam)), y = ToDip(GET_Y_LPARAM(lParam));
    if (resizing >= 0) {
      resizing = -1;
      ReleaseCapture();
      return true;
    }
    if (pressedHeader >= 0) {
      const int column = pressedHeader;
      pressedHeader = -1;
      ReleaseCapture();
      if (ColumnAt(x) == column && y < HeaderHeight()) {
        sortDescending = sortColumn == column && !sortDescending;
        sortColumn = column;
        Sort();
        ScrollRowIntoView(focusRow);
      }
      Invalidate();
      return true;
    }
    if (pressedRemove >= 0) {
      const int row = pressedRemove;
      pressedRemove = -1;
      ReleaseCapture();
      Invalidate();
      const bool inside = row < static_cast<int>(rows.size()) && RemoveRect(row).Contains(x, y);
      if (inside && onRemove) onRemove(rows[row]);
      return true;
    }
    if (dragging) {
      lastDragY = y;
      ReleaseCapture();
      return true;
    }
    const TrackPtr single = pendingSingle;
    pendingSingle = nullptr;
    dragCandidate = nullptr;
    if (GetCapture() == hwnd) ReleaseCapture();
    if (single) Select(single);
    return true;
  }
  case WM_CAPTURECHANGED: {
    resizing = -1;
    pressedHeader = -1;
    pressedRemove = -1;
    // A capture lost to Escape or another window cancels; a button release drops.
    const bool drop = dragging && GetKeyState(VK_LBUTTON) >= 0 && GetKeyState(VK_ESCAPE) >= 0;
    if (dragging) EndDrag(drop, lastDragY);
    return false;
  }
  case WM_RBUTTONDOWN: {
    SetFocus(hwnd);
    const int row = RowAt(ToDip(GET_Y_LPARAM(lParam)));
    if (row >= 0 && !IsSelected(rows[row])) ClickRow(row, false, false);
    return true;
  }
  case WM_CONTEXTMENU: {
    POINT screen{ GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) };
    TrackPtr row;
    if (screen.x == -1 && screen.y == -1) {
      const int focused = focusRow >= 0 ? focusRow : 0;
      const float top = HeaderHeight() + focused * RowHeight - offset + RowHeight / 2;
      screen = { static_cast<LONG>(24 * Scale()), static_cast<LONG>(std::clamp(top, HeaderHeight(), height) * Scale()) };
      ClientToScreen(hwnd, &screen);
    }
    else {
      POINT client = screen;
      ScreenToClient(hwnd, &client);
      const int index = RowAt(ToDip(client.y));
      if (index >= 0) row = rows[index];
    }
    if (onContextMenu) onContextMenu(screen, row);
    return true;
  }
  case WM_KEYDOWN: {
    const bool control = GetKeyState(VK_CONTROL) < 0, shift = GetKeyState(VK_SHIFT) < 0;
    const int page = std::max(1, static_cast<int>((height - HeaderHeight()) / RowHeight) - 1);
    switch (wParam) {
    case VK_UP: MoveFocus(focusRow - 1, shift, control); return true;
    case VK_DOWN: MoveFocus(focusRow + 1, shift, control); return true;
    case VK_PRIOR: MoveFocus(focusRow - page, shift, control); return true;
    case VK_NEXT: MoveFocus(focusRow + page, shift, control); return true;
    case VK_HOME: MoveFocus(0, shift, control); return true;
    case VK_END: MoveFocus(static_cast<int>(rows.size()) - 1, shift, control); return true;
    case VK_ESCAPE:
      if (dragging) ReleaseCapture();
      return true;
    case 'A':
      if (control) SetSelection(rows, primary);
      return true;
    }
    return false;
  }
  case WM_MOUSEWHEEL: {
    const int delta = GET_WHEEL_DELTA_WPARAM(wParam);
    UINT lines = 3;
    SystemParametersInfoW(SPI_GETWHEELSCROLLLINES, 0, &lines, 0);
    ScrollTo(offset - delta / static_cast<float>(WHEEL_DELTA) * static_cast<float>(lines) * 16);
    return true;
  }
  case WM_VSCROLL: {
    SCROLLINFO info{ sizeof(info), SIF_ALL };
    GetScrollInfo(hwnd, SB_VERT, &info);
    const float view = height - HeaderHeight();
    float target = offset;
    switch (LOWORD(wParam)) {
    case SB_LINEUP: target -= RowHeight; break;
    case SB_LINEDOWN: target += RowHeight; break;
    case SB_PAGEUP: target -= view; break;
    case SB_PAGEDOWN: target += view; break;
    case SB_TOP: target = 0; break;
    case SB_BOTTOM: target = 1e9f; break;
    case SB_THUMBTRACK:
    case SB_THUMBPOSITION: target = ToDip(info.nTrackPos); break;
    }
    ScrollTo(target);
    return true;
  }
  case WM_DROPFILES: {
    const auto drop = reinterpret_cast<HDROP>(wParam);
    std::vector<std::wstring> paths;
    const UINT count = DragQueryFileW(drop, 0xFFFFFFFF, nullptr, 0);
    for (UINT i = 0; i < count; ++i) {
      const UINT length = DragQueryFileW(drop, i, nullptr, 0);
      std::wstring path(length, L'\0');
      DragQueryFileW(drop, i, path.data(), length + 1);
      paths.push_back(std::move(path));
    }
    DragFinish(drop);
    if (onDropFiles && !paths.empty()) onDropFiles(std::move(paths));
    return true;
  }
  }
  return false;
}

} // namespace wplayer
