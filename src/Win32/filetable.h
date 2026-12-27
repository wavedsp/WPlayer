/************************************************************************
 *
 *  WPlayer - File table
 *
 *  FILE:      filetable.h
 *
 *  PURPOSE:   The painted DataGrid of playlist files used by the main
 *             window and the New playlist dialog: sortable columns that
 *             can be resized, extended multi-selection, the per-row remove
 *             button, Explorer file drops and internal drag reordering
 *             with an insertion line and edge autoscroll.
 *
 *  Update:    2026.11 Native Win32 port (2.0.0)
 *
 ************************************************************************/

#pragma once

#include "models.h"
#include "panel.h"

#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace wplayer {

enum class ColumnKey { Sequence, FileName, Title, Artist, Duration, Album, Format, Remove };

struct TableColumn {
  ColumnKey key = ColumnKey::FileName;
  std::wstring header;
  float width = 0;        // fixed width in DIPs, or 0 for a star column
  float star = 0;
  float minimum = 0;
  bool sortable = true;
  std::optional<float> resized;   // set once the user drags its edge
  float actual = 0;
};

class FileTable : public Panel {
public:
  HWND Create(HWND parent, std::vector<TableColumn> columns, bool reorderable);
  // tracks is the underlying (playlist) order; the selection is kept where possible.
  void SetTracks(std::vector<TrackPtr> tracks);
  // Track values changed (renumbering, playing state, edits): re-sort and repaint.
  void Refresh();
  const std::vector<TrackPtr>& Rows() const { return rows; }
  // In display order.
  std::vector<TrackPtr> Selected() const;
  // WPF's SelectedItem: the row the selection started from.
  const TrackPtr& Primary() const { return primary; }
  void Select(const TrackPtr& track);
  void SetSelection(const std::vector<TrackPtr>& tracks, const TrackPtr& primaryTrack);
  void ClearSort();
  void ScrollIntoView(const TrackPtr& track);
  void SetEmptyText(std::wstring text);
  void ThemeChanged() override;

  std::function<void()> onSelectionChanged;
  std::function<void(const TrackPtr&)> onActivate;
  std::function<void(const TrackPtr&)> onRemove;
  // row is the track under the pointer (null for the keyboard or empty space).
  std::function<void(POINT screen, const TrackPtr& row)> onContextMenu;
  // insertion is an index into the underlying order, as Reordering.Move takes it.
  std::function<void(const std::vector<TrackPtr>& moving, int insertion)> onReorder;
  std::function<void(std::vector<std::wstring> paths)> onDropFiles;

protected:
  void OnPaint(Canvas& canvas) override;
  void OnLayout() override;
  bool OnMessage(UINT message, WPARAM wParam, LPARAM lParam, LRESULT& result) override;
  void OnFinger(float distance, bool) override { ScrollTo(offset - distance); }

private:
  float HeaderHeight() const;
  int RowAt(float y) const;
  int ColumnAt(float x) const;
  int ResizeEdgeAt(float x, float y) const;
  RectF RemoveRect(int row) const;
  void LayoutColumns();
  void Sort();
  void UpdateScroll();
  void ScrollTo(float offset);
  void ScrollRowIntoView(int row);
  void ClickRow(int row, bool control, bool shift);
  void MoveFocus(int row, bool shift, bool control);
  void SelectRange(int from, int to, bool keepExisting);
  bool IsSelected(const TrackPtr& track) const;
  void Changed();
  std::optional<int> InsertionAt(float y, float& lineY) const;
  void EndDrag(bool drop, float y);
  std::wstring CellText(const Track& track, ColumnKey key) const;
  void UpdateRowTip(int row, float x);

  std::vector<TableColumn> columns;
  bool reorderable = false;
  std::vector<TrackPtr> tracks;   // underlying order
  std::vector<TrackPtr> rows;     // display order
  std::vector<TrackPtr> selection;
  TrackPtr primary;
  int focusRow = -1;
  int anchorRow = -1;
  int sortColumn = -1;
  bool sortDescending = false;
  float offset = 0;
  int hotRemove = -1;
  int pressedRemove = -1;
  int pressedHeader = -1;
  std::wstring emptyText;
  Widget* rowTip = nullptr;

  // Column resizing
  int resizing = -1;
  float resizeStart = 0;
  float resizeOrigin = 0;

  // Reordering
  TrackPtr dragCandidate;
  TrackPtr pendingSingle;
  POINT dragStart{};
  bool dragging = false;
  std::optional<float> insertionLine;
  float lastDragY = 0;
};

} // namespace wplayer
