/************************************************************************
 *
 *  WPlayer - Dialogs
 *
 *  FILE:      dialogs.cpp
 *
 *  PURPOSE:   The 1.x dialogs rebuilt on a small modal-window base:
 *             painted labels, buttons, check boxes and combo faces from
 *             panel.cpp, native EDIT controls in painted frames, and the
 *             file table and a simple list for the tabular parts. Texts,
 *             sizes, validation and busy/cancel behaviour follow the WPF
 *             windows they replace.
 *
 *  Update:    2026.11 Native Win32 port (2.0.0)
 *
 ************************************************************************/

#include "dialogs.h"

#include "filetable.h"
#include "importer.h"
#include "lyrics.h"
#include "panel.h"
#include "tags.h"

#include <commctrl.h>
#include <shobjidl.h>
#include <windowsx.h>

#include <algorithm>
#include <cmath>
#include <map>

namespace wplayer::Dialogs {

namespace {

// ===== Shared helpers =====

TextStyle Wrapped(float size = 13, bool semibold = false)
{
  TextStyle style;
  style.size = size;
  style.semibold = semibold;
  style.wrap = true;
  style.ellipsis = false;
  style.centerVertically = false;
  return style;
}

float TextHeight(const std::wstring& text, const TextStyle& style, float width)
{
  return Gfx::Measure(text.empty() ? L" " : text, style, std::max(1.0f, width)).height;
}

std::wstring WindowText(HWND window)
{
  const int length = GetWindowTextLengthW(window);
  std::wstring text(static_cast<size_t>(length) + 1, L'\0');
  GetWindowTextW(window, text.data(), length + 1);
  text.resize(static_cast<size_t>(length));
  return text;
}

std::wstring WithCrLf(const std::wstring& text)
{
  std::wstring result;
  result.reserve(text.size() + text.size() / 16);
  for (size_t i = 0; i < text.size(); ++i) {
    if (text[i] == L'\n' && (i == 0 || text[i - 1] != L'\r')) result += L'\r';
    result += text[i];
  }
  return result;
}

std::wstring Join(const std::vector<std::wstring>& lines, size_t limit, const wchar_t* separator)
{
  std::wstring text;
  for (size_t i = 0; i < lines.size() && i < limit; ++i) {
    if (i > 0) text += separator;
    text += lines[i];
  }
  return text;
}

constexpr float LineGap = 0;
constexpr float BoxHeight = 30;
constexpr float RowPitch = 36;   // a 30 DIP button plus its 3 DIP margins

// ===== TextList =====

// A WPF ListBox with the App.xaml item style: single selection, text rows.
class TextList : public Panel {
public:
  void Open(HWND parent)
  {
    Create(parent, WS_CHILD | WS_VISIBLE | WS_TABSTOP | WS_VSCROLL | WS_CLIPSIBLINGS);
    Theme::StyleScrollbars(hwnd);
    UpdateScroll();
  }
  void SetItems(std::vector<std::wstring> list)
  {
    items = std::move(list);
    selected = -1;
    offset = 0;
    UpdateScroll();
    Invalidate();
  }
  void Append(std::wstring item)
  {
    items.push_back(std::move(item));
    UpdateScroll();
    ScrollTo(1e9f);
    Invalidate();
  }
  int Selected() const { return selected; }
  // Raises onSelect like a WPF SelectedItem assignment.
  void Select(int index)
  {
    const int value = index >= 0 && index < static_cast<int>(items.size()) ? index : -1;
    if (value == selected) return;
    selected = value;
    Invalidate();
    if (onSelect) onSelect();
  }
  void SetEnabled(bool value)
  {
    enabled = value;
    EnableWindow(hwnd, value);
    Invalidate();
  }
  std::function<void()> onSelect;

protected:
  static constexpr float Pitch = 33;
  void OnLayout() override { UpdateScroll(); }
  void OnPaint(Canvas& c) override
  {
    const Palette& p = Theme::Current();
    c.Clear(p.surface);
    const float opacity = enabled ? 1.0f : 0.6f;
    TextStyle style;
    c.PushClip({ 1, 1, width - 1, height - 1 });
    for (size_t i = 0; i < items.size(); ++i) {
      const float top = 1 + i * Pitch - offset;
      if (top + Pitch < 0) continue;
      if (top > height) break;
      const RectF item{ 4, top + 2, width - 4, top + Pitch - 2 };
      if (static_cast<int>(i) == selected) c.FillRound(item, 3, p.selection, opacity);
      else if (static_cast<int>(i) == hover && enabled) c.FillRound(item, 3, p.controlHover);
      c.Text(items[i], item.Inset(9, 0, 9, 0), style, p.text, opacity);
    }
    c.PopClip();
    c.Border({ 0, 0, width, height }, 1, 1, 1, 1, p.panelBorder);
  }
  void OnFinger(float distance, bool) override { ScrollTo(offset - distance); }
  bool OnMessage(UINT message, WPARAM wParam, LPARAM lParam, LRESULT& result) override
  {
    switch (message) {
    case WM_GETDLGCODE:
      result = DLGC_WANTARROWS;
      return true;
    case WM_LBUTTONDOWN: {
      if (!enabled) return true;
      SetFocus(hwnd);
      const int index = IndexAt(ToDip(GET_Y_LPARAM(lParam)));
      if (index >= 0) Select(index);
      return true;
    }
    case WM_MOUSEMOVE: {
      const int index = IndexAt(ToDip(GET_Y_LPARAM(lParam)));
      if (index != hover) {
        hover = index;
        TRACKMOUSEEVENT track{ sizeof(track), TME_LEAVE, hwnd, 0 };
        TrackMouseEvent(&track);
        Invalidate();
      }
      return true;
    }
    case WM_MOUSELEAVE:
      hover = -1;
      Invalidate();
      return true;
    case WM_KEYDOWN:
      if (!enabled || items.empty()) return false;
      if (wParam == VK_UP) Select(std::max(0, selected - 1));
      else if (wParam == VK_DOWN) Select(std::min(static_cast<int>(items.size()) - 1, selected + 1));
      else return false;
      ScrollIntoView(selected);
      return true;
    case WM_MOUSEWHEEL:
      ScrollTo(offset - GET_WHEEL_DELTA_WPARAM(wParam) / static_cast<float>(WHEEL_DELTA) * 3 * 16);
      return true;
    case WM_VSCROLL: {
      SCROLLINFO info{ sizeof(info), SIF_ALL };
      GetScrollInfo(hwnd, SB_VERT, &info);
      float target = offset;
      switch (LOWORD(wParam)) {
      case SB_LINEUP: target -= Pitch; break;
      case SB_LINEDOWN: target += Pitch; break;
      case SB_PAGEUP: target -= height; break;
      case SB_PAGEDOWN: target += height; break;
      case SB_THUMBTRACK:
      case SB_THUMBPOSITION: target = ToDip(info.nTrackPos); break;
      }
      ScrollTo(target);
      return true;
    }
    }
    return false;
  }

private:
  int IndexAt(float y) const
  {
    const int index = static_cast<int>(std::floor((y - 1 + offset) / Pitch));
    return y >= 0 && index >= 0 && index < static_cast<int>(items.size()) ? index : -1;
  }
  float Content() const { return 2 + Pitch * static_cast<float>(items.size()); }
  void UpdateScroll()
  {
    if (!hwnd) return;
    offset = std::clamp(offset, 0.0f, std::max(0.0f, Content() - height));
    const float s = Scale();
    SCROLLINFO info{ sizeof(info), SIF_RANGE | SIF_PAGE | SIF_POS };
    info.nMax = static_cast<int>(std::ceil(Content() * s)) - 1;
    info.nPage = static_cast<UINT>(height * s);
    info.nPos = static_cast<int>(offset * s);
    const bool needed = Content() > height + 0.5f;
    ShowScrollBar(hwnd, SB_VERT, needed);
    if (needed) SetScrollInfo(hwnd, SB_VERT, &info, TRUE);
  }
  void ScrollTo(float value)
  {
    const float clamped = std::clamp(value, 0.0f, std::max(0.0f, Content() - height));
    if (clamped == offset) return;
    offset = clamped;
    UpdateScroll();
    Invalidate();
  }
  void ScrollIntoView(int index)
  {
    const float top = index * Pitch;
    if (top < offset) ScrollTo(top);
    else if (top + Pitch + 2 > offset + height) ScrollTo(top + Pitch + 2 - height);
  }
  std::vector<std::wstring> items;
  int selected = -1;
  int hover = -1;
  float offset = 0;
  bool enabled = true;
};

// ===== ModalWindow =====

struct Dimensions {
  float width = 0;          // outer, as WPF's Width
  float height = 0;         // outer; 0 sizes to content
  bool resizable = false;
  float minWidth = 0;
  float minHeight = 0;
};

class ModalWindow : public Panel {
public:
  ~ModalWindow() override
  {
    if (font) DeleteObject(font);
    if (brush) DeleteObject(brush);
  }
  bool Run(HWND owner);

protected:
  struct EditBox {
    HWND hwnd = nullptr;
    RectF frame;
    bool multiline = false;
    std::function<void()> onChange;
  };
  struct ComboData {
    std::vector<std::wstring> items;
    int selected = 0;
  };

  virtual const wchar_t* Title() const = 0;
  virtual Dimensions Size() const = 0;
  virtual void Build() = 0;
  virtual void Arrange() = 0;
  virtual float ContentHeight(float) const { return 0; }
  virtual void Draw(Canvas&) {}
  virtual void Shown() {}
  // Enter outside a multi-line box: the IsDefault button.
  virtual void Accept() {}
  // Escape, the close box and Cancel.
  virtual void Cancel() { Finish(false); }

  void Finish(bool result)
  {
    accepted = result;
    done = true;
  }
  // SizeToContent: the window follows ContentHeight after the content changed.
  void Fit();
  EditBox& AddEdit(int maxLength, DWORD style = 0);
  void SetFrame(EditBox& box, const RectF& frame);
  Widget& AddButton(std::wstring text, std::function<void()> onClick);
  Widget& AddCheck(std::wstring text, std::function<void()> onClick = {});
  Widget& AddCombo(std::vector<std::wstring> items, int selected);
  int ComboIndex(const Widget& combo) const { return combos.at(&combo).selected; }
  void PlaceButtons(std::initializer_list<std::pair<Widget*, float>> buttons, float right, float bottom) const;
  void ShowMenu(Widget& anchor, const std::vector<std::wstring>& items, int checked, const std::function<void(int)>& chosen);
  void SetEnabled(EditBox& box, bool enabled);

  std::vector<std::unique_ptr<EditBox>> edits;
  std::map<const Widget*, ComboData> combos;
  bool accepted = false;
  bool done = false;
  int pending = 0;   // running coroutines that refer to this window

private:
  void OnPaint(Canvas& c) final;
  void OnLayout() final;
  bool OnMessage(UINT message, WPARAM wParam, LPARAM lParam, LRESULT& result) final;
  bool PreTranslate(MSG& message);
  void UpdateFont();
  HFONT font = nullptr;
  HBRUSH brush = nullptr;
  int fontDpi = 0;
};

/*****************************************************************************
 * ModalWindow::Run
 *
 * Mirrors ShowDialog: owner disabled, nested loop, owner re-enabled before
 * the window is destroyed so activation returns to it. The loop keeps
 * pumping after the window hides until coroutines that refer to it have
 * finished, because they are resumed through the main window's queue.
 *
 *****************************************************************************/
bool ModalWindow::Run(HWND owner)
{
  const Dimensions size = Size();
  const DWORD style = WS_POPUP | WS_CAPTION | WS_SYSMENU | WS_CLIPCHILDREN |
    (size.resizable ? WS_THICKFRAME | WS_MAXIMIZEBOX | WS_MINIMIZEBOX : 0);
  const DWORD exStyle = WS_EX_DLGMODALFRAME | WS_EX_CONTROLPARENT;
  Create(owner, style, exStyle);
  SetWindowTextW(hwnd, Title());
  Theme::StyleWindow(hwnd);
  UpdateFont();
  Build();

  const UINT dpi = GetDpiForWindow(owner);
  const float scale = dpi / 96.0f;
  RECT frame{ 0, 0, 100, 100 };
  AdjustWindowRectExForDpi(&frame, style, FALSE, exStyle, dpi);
  const int frameWidth = (frame.right - frame.left) - 100;
  const int frameHeight = (frame.bottom - frame.top) - 100;
  const int outerWidth = static_cast<int>(std::lround(size.width * scale));
  const float clientWidth = (outerWidth - frameWidth) / scale;
  const int outerHeight = size.height > 0 ? static_cast<int>(std::lround(size.height * scale)) :
    static_cast<int>(std::lround(ContentHeight(clientWidth) * scale)) + frameHeight;
  RECT ownerRect{};
  GetWindowRect(owner, &ownerRect);
  MONITORINFO monitor{ sizeof(monitor) };
  GetMonitorInfoW(MonitorFromWindow(owner, MONITOR_DEFAULTTONEAREST), &monitor);
  const RECT& work = monitor.rcWork;
  const int x = std::clamp(static_cast<int>((ownerRect.left + ownerRect.right - outerWidth) / 2), static_cast<int>(work.left),
    std::max(static_cast<int>(work.left), static_cast<int>(work.right - outerWidth)));
  const int y = std::clamp(static_cast<int>((ownerRect.top + ownerRect.bottom - outerHeight) / 2), static_cast<int>(work.top),
    std::max(static_cast<int>(work.top), static_cast<int>(work.bottom - outerHeight)));
  SetWindowPos(hwnd, nullptr, x, y, outerWidth, outerHeight, SWP_NOZORDER | SWP_NOACTIVATE);
  OnLayout();

  EnableWindow(owner, FALSE);
  ShowWindow(hwnd, SW_SHOW);
  SetForegroundWindow(hwnd);
  SetFocus(hwnd);
  Shown();
  MSG message{};
  bool quit = false;
  bool hidden = false;
  while (!done || pending > 0) {
    if (done && !hidden) {
      EnableWindow(owner, TRUE);
      ShowWindow(hwnd, SW_HIDE);
      hidden = true;
    }
    const BOOL got = GetMessageW(&message, nullptr, 0, 0);
    if (got <= 0) {
      quit = true;
      break;
    }
    const bool handled = PreTranslate(message);
    if (handled) continue;
    const BOOL dialogMessage = IsDialogMessageW(hwnd, &message);
    if (dialogMessage) continue;
    TranslateMessage(&message);
    DispatchMessageW(&message);
  }
  EnableWindow(owner, TRUE);
  SetActiveWindow(owner);
  DestroyWindow(hwnd);
  hwnd = nullptr;
  if (quit) PostQuitMessage(static_cast<int>(message.wParam));
  return accepted;
}

bool ModalWindow::PreTranslate(MSG& message)
{
  if (message.message != WM_KEYDOWN || done) return false;
  if (message.hwnd != hwnd && !IsChild(hwnd, message.hwnd)) return false;
  const HWND focus = GetFocus();
  const bool inEdit = std::any_of(edits.begin(), edits.end(), [&](const auto& box) { return box->hwnd == focus; });
  const bool multiline = inEdit && (GetWindowLongW(focus, GWL_STYLE) & ES_MULTILINE) != 0;
  switch (message.wParam) {
  case VK_ESCAPE:
    Cancel();
    return true;
  case VK_RETURN:
    if (multiline && (GetWindowLongW(focus, GWL_STYLE) & ES_WANTRETURN) != 0) return false;
    Accept();
    return true;
  case 'A':
    if (inEdit && GetKeyState(VK_CONTROL) < 0) {
      SendMessageW(focus, EM_SETSEL, 0, -1);
      return true;
    }
    return false;
  }
  return false;
}

void ModalWindow::UpdateFont()
{
  const int dpi = static_cast<int>(GetDpiForWindow(hwnd));
  if (dpi == fontDpi && font) return;
  if (font) DeleteObject(font);
  fontDpi = dpi;
  font = CreateFontW(-MulDiv(13, dpi, 96), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
    CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");
  for (const auto& box : edits) SendMessageW(box->hwnd, WM_SETFONT, reinterpret_cast<WPARAM>(font), TRUE);
}

void ModalWindow::Fit()
{
  if (Size().height > 0 || !hwnd) return;
  RECT window{}, client{};
  GetWindowRect(hwnd, &window);
  GetClientRect(hwnd, &client);
  const int frameHeight = (window.bottom - window.top) - (client.bottom - client.top);
  const int outerHeight = static_cast<int>(std::lround(ContentHeight(width) * Scale())) + frameHeight;
  if (outerHeight == window.bottom - window.top) return;
  SetWindowPos(hwnd, nullptr, 0, 0, window.right - window.left, outerHeight, SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOMOVE);
}

ModalWindow::EditBox& ModalWindow::AddEdit(int maxLength, DWORD style)
{
  auto box = std::make_unique<EditBox>();
  box->multiline = (style & ES_MULTILINE) != 0;
  box->hwnd = CreateWindowExW(0, L"EDIT", L"", WS_CHILD | WS_VISIBLE | WS_TABSTOP | (box->multiline ? 0 : ES_AUTOHSCROLL) | style,
    0, 0, 0, 0, hwnd, nullptr, GetModuleHandleW(nullptr), nullptr);
  SendMessageW(box->hwnd, WM_SETFONT, reinterpret_cast<WPARAM>(font), FALSE);
  if (maxLength > 0) SendMessageW(box->hwnd, EM_SETLIMITTEXT, static_cast<WPARAM>(maxLength), 0);
  Theme::StyleScrollbars(box->hwnd);
  edits.push_back(std::move(box));
  return *edits.back();
}

void ModalWindow::SetFrame(EditBox& box, const RectF& frame)
{
  box.frame = frame;
  const float s = Scale();
  RectF inner = frame.Inset(7, 5, 7, 5);
  if (!box.multiline) {
    // A single-line EDIT draws with the GDI font from the top of its client
    // area; it must be at least tmHeight tall or descenders get clipped.
    float line = Gfx::LineHeight(TextStyle{});
    if (HDC dc = GetDC(box.hwnd)) {
      const HGDIOBJ previous = SelectObject(dc, font);
      TEXTMETRICW metrics{};
      if (GetTextMetricsW(dc, &metrics)) line = std::max(line, static_cast<float>(metrics.tmHeight) / s);
      SelectObject(dc, previous);
      ReleaseDC(box.hwnd, dc);
    }
    const float top = (frame.top + frame.bottom - line) / 2;
    inner = { frame.left + 7, top, frame.right - 7, top + line };
  }
  const int left = static_cast<int>(std::lround(inner.left * s)), top = static_cast<int>(std::lround(inner.top * s));
  SetWindowPos(box.hwnd, nullptr, left, top, std::max(0, static_cast<int>(std::lround(inner.right * s)) - left),
    std::max(0, static_cast<int>(std::lround(inner.bottom * s)) - top), SWP_NOZORDER | SWP_NOACTIVATE);
}

void ModalWindow::SetEnabled(EditBox& box, bool enabled)
{
  EnableWindow(box.hwnd, enabled);
  Invalidate();
}

Widget& ModalWindow::AddButton(std::wstring text, std::function<void()> onClick)
{
  Widget& button = Add(WidgetType::Button);
  button.text = std::move(text);
  button.onClick = std::move(onClick);
  return button;
}

Widget& ModalWindow::AddCheck(std::wstring text, std::function<void()> onClick)
{
  Widget& check = Add(WidgetType::Check);
  check.text = std::move(text);
  check.onClick = std::move(onClick);
  return check;
}

Widget& ModalWindow::AddCombo(std::vector<std::wstring> items, int selected)
{
  Widget& combo = Add(WidgetType::Combo);
  combo.text = items.at(static_cast<size_t>(selected));
  combos[&combo] = { std::move(items), selected };
  Widget* face = &combo;
  combo.onClick = [this, face] {
    ComboData& data = combos.at(face);
    ShowMenu(*face, data.items, data.selected, [this, face](int index) {
      ComboData& chosen = combos.at(face);
      chosen.selected = index;
      face->text = chosen.items[static_cast<size_t>(index)];
      Invalidate();
    });
  };
  return combo;
}

void ModalWindow::ShowMenu(Widget& anchor, const std::vector<std::wstring>& items, int checked, const std::function<void(int)>& chosen)
{
  HMENU menu = CreatePopupMenu();
  for (size_t i = 0; i < items.size(); ++i) {
    const UINT flags = MF_STRING | (static_cast<int>(i) == checked ? MF_CHECKED : 0);
    AppendMenuW(menu, flags, i + 1, items[i].c_str());
  }
  const float s = Scale();
  POINT point{ static_cast<LONG>(anchor.rect.left * s), static_cast<LONG>(anchor.rect.bottom * s) };
  ClientToScreen(hwnd, &point);
  anchor.active = true;
  Invalidate();
  const UINT command = Theme::TrackMenu(menu, TPM_RETURNCMD | TPM_LEFTALIGN | TPM_TOPALIGN, point.x, point.y, hwnd);
  DestroyMenu(menu);
  anchor.active = false;
  Invalidate();
  if (command > 0) chosen(static_cast<int>(command) - 1);
}

void ModalWindow::PlaceButtons(std::initializer_list<std::pair<Widget*, float>> buttons, float right, float bottom) const
{
  TextStyle style;
  std::vector<std::pair<Widget*, float>> list(buttons);
  for (auto it = list.rbegin(); it != list.rend(); ++it) {
    Widget* button = it->first;
    const float buttonWidth = std::max(it->second, Gfx::Measure(button->text, style).width + 26);
    button->rect = { right - 3 - buttonWidth, bottom - 3 - Metrics::ButtonHeight, right - 3, bottom - 3 };
    right -= buttonWidth + 6;
  }
}

void ModalWindow::OnLayout()
{
  UpdateFont();
  Arrange();
}

void ModalWindow::OnPaint(Canvas& c)
{
  const Palette& p = Theme::Current();
  c.Clear(p.windowBackground);
  Draw(c);
  const HWND focus = GetFocus();
  for (const auto& box : edits) {
    if (!IsWindowVisible(box->hwnd)) continue;
    const bool enabled = IsWindowEnabled(box->hwnd) != FALSE;
    const RectF frame = c.Snap(box->frame);
    c.FillRound(frame, 3, p.surface, enabled ? 1.0f : 0.5f);
    c.StrokeRound(frame, 3, focus == box->hwnd ? p.accent : p.panelBorder, 1, enabled ? 1.0f : 0.5f);
  }
  DrawWidgets(c);
}

bool ModalWindow::OnMessage(UINT message, WPARAM wParam, LPARAM lParam, LRESULT& result)
{
  switch (message) {
  case WM_CTLCOLOREDIT:
  case WM_CTLCOLORSTATIC: {
    const Palette& p = Theme::Current();
    if (!brush) brush = CreateSolidBrush(p.surface.ToColorRef());
    const auto dc = reinterpret_cast<HDC>(wParam);
    const bool enabled = IsWindowEnabled(reinterpret_cast<HWND>(lParam)) != FALSE;
    SetTextColor(dc, (enabled ? p.text : p.muted).ToColorRef());
    SetBkColor(dc, p.surface.ToColorRef());
    result = reinterpret_cast<LRESULT>(brush);
    return true;
  }
  case WM_COMMAND: {
    const auto control = reinterpret_cast<HWND>(lParam);
    const WORD code = HIWORD(wParam);
    for (const auto& box : edits) {
      if (box->hwnd != control) continue;
      if (code == EN_CHANGE && box->onChange) box->onChange();
      if (code == EN_SETFOCUS || code == EN_KILLFOCUS) Invalidate();
    }
    result = 0;
    return true;
  }
  case WM_GETMINMAXINFO: {
    const Dimensions size = Size();
    auto* info = reinterpret_cast<MINMAXINFO*>(lParam);
    const float s = Scale();
    if (size.minWidth > 0) info->ptMinTrackSize.x = static_cast<LONG>(std::lround(size.minWidth * s));
    if (size.minHeight > 0) info->ptMinTrackSize.y = static_cast<LONG>(std::lround(size.minHeight * s));
    result = 0;
    return true;
  }
  case WM_CLOSE:
    Cancel();
    result = 0;
    return true;
  }
  return false;
}

// ===== Rename playlist =====

class NameWindow : public ModalWindow {
public:
  explicit NameWindow(std::wstring current) : value(std::move(current)) {}
  std::wstring value;

protected:
  const wchar_t* Title() const override { return L"Rename playlist"; }
  Dimensions Size() const override { return { 420, 0 }; }
  float ContentHeight(float) const override { return 20 + Gfx::LineHeight(TextStyle{}) + 8 + BoxHeight + 15 + RowPitch + 20; }
  void Build() override
  {
    box = &AddEdit(120);
    SetWindowTextW(box->hwnd, value.c_str());
    cancel = &AddButton(L"Cancel", [this] { Cancel(); });
    save = &AddButton(L"Rename", [this] { Accept(); });
  }
  void Arrange() override
  {
    const float line = Gfx::LineHeight(TextStyle{});
    SetFrame(*box, { 20, 20 + line + 8, width - 20, 20 + line + 8 + BoxHeight });
    PlaceButtons({ { cancel, 85.0f }, { save, 85.0f } }, width - 20 + 3, height - 20 + 3);
  }
  void Draw(Canvas& c) override
  {
    c.Text(L"Playlist name", { 20, 20, width - 20, 20 + Gfx::LineHeight(TextStyle{}) }, TextStyle{}, Theme::Current().text);
  }
  void Shown() override
  {
    SetFocus(box->hwnd);
    SendMessageW(box->hwnd, EM_SETSEL, 0, -1);
  }
  void Accept() override
  {
    value = Trim(WindowText(box->hwnd));
    if (value.empty()) SetFocus(box->hwnd);
    else Finish(true);
  }

private:
  EditBox* box = nullptr;
  Widget* cancel = nullptr;
  Widget* save = nullptr;
};

// ===== New playlist =====

class PlaylistWindow : public ModalWindow {
public:
  PlaylistWindow(const PlayerSettings& playerSettings, const std::vector<std::wstring>& names)
    : settings(playerSettings), existingNames(names) {}
  ~PlaylistWindow() override { lifetime->store(true); }
  NewPlaylist result;

protected:
  const wchar_t* Title() const override { return L"New playlist"; }
  Dimensions Size() const override { return { 720, 510, true, 560, 360 }; }
  void Build() override
  {
    nameBox = &AddEdit(120);
    add = &AddButton(L"+ Add Files", [this] {
      auto paths = PickAudioFiles(hwnd, L"Add audio files");
      if (!paths.empty()) AddAsync(std::move(paths)).Detach();
    });
    cancel = &AddButton(L"Cancel", [this] { Cancel(); });
    save = &AddButton(L"Create playlist", [this] { Accept(); });
    table.Create(hwnd, {
      { ColumnKey::Sequence, L"#", 44, 0, 0, false },
      { ColumnKey::FileName, L"File name", 0, 1, 200, false },
      { ColumnKey::Duration, L"Length", 90, 0, 0, false },
      { ColumnKey::Format, L"Type", 65, 0, 0, false },
      { ColumnKey::Remove, L"", 45, 0, 0, false },
    }, false);
    table.SetEmptyText(L"Drop RAW, WAV, MP3 or WMA files here.");
    table.onRemove = [this](const TrackPtr& track) {
      std::erase(tracks, track);
      UpdateCount();
    };
    table.onDropFiles = [this](std::vector<std::wstring> paths) { AddAsync(std::move(paths)).Detach(); };
    UpdateCount();
  }
  void Arrange() override
  {
    const float line = Gfx::LineHeight(TextStyle{});
    float y = 18 + line + 6;
    SetFrame(*nameBox, { 18, y, width - 18, y + BoxHeight });
    y += BoxHeight + 8;
    const float addWidth = Gfx::Measure(add->text, TextStyle{}).width + 26;
    add->rect = { 18 + 3, y + 3, 18 + 3 + addWidth, y + 3 + Metrics::ButtonHeight };
    addRow = y;
    y += RowPitch + 8;
    PlaceButtons({ { cancel, 85.0f }, { save, 120.0f } }, width - 18 + 3, height - 18 + 3);
    const float tableBottom = height - 18 - RowPitch + 3 - 12;
    tableRect = { 18, y, width - 18, std::max(y + 40, tableBottom) };
    const float s = Scale();
    const RectF inner = tableRect.Inset(1);
    table.Place(static_cast<int>(std::lround(inner.left * s)), static_cast<int>(std::lround(inner.top * s)),
      static_cast<int>(std::lround(inner.Width() * s)), static_cast<int>(std::lround(inner.Height() * s)));
  }
  void Draw(Canvas& c) override
  {
    const Palette& p = Theme::Current();
    TextStyle heading;
    heading.semibold = true;
    const float line = Gfx::LineHeight(TextStyle{});
    c.Text(L"Playlist name", { 18, 18, width - 18, 18 + line }, heading, p.text);
    c.Text(L"or drag audio files into the list below", { add->rect.right + 3 + 10, addRow, width - 18, addRow + RowPitch },
      TextStyle{}, p.muted);
    c.Text(std::to_wstring(tracks.size()) + L" files", { 18, height - 18 - RowPitch, width / 2, height - 18 }, TextStyle{}, p.muted);
    c.Border(tableRect, 1, 1, 1, 1, p.panelBorder);
  }
  void Shown() override { SetFocus(nameBox->hwnd); }
  void Accept() override
  {
    if (!save->enabled) return;
    result.name = Trim(WindowText(nameBox->hwnd));
    if (result.name.empty()) {
      MessageBoxW(hwnd, L"Enter a playlist name.", L"WPlayer", MB_OK | MB_ICONINFORMATION);
      SetFocus(nameBox->hwnd);
      return;
    }
    const bool exists = std::any_of(existingNames.begin(), existingNames.end(),
      [&](const std::wstring& name) { return EqualsIgnoreCase(name, result.name); });
    if (exists) {
      MessageBoxW(hwnd, L"A playlist with that name already exists. Choose another name.", L"WPlayer", MB_OK | MB_ICONINFORMATION);
      SetFocus(nameBox->hwnd);
      return;
    }
    result.tracks = tracks;
    Finish(true);
  }
  void Cancel() override
  {
    lifetime->store(true);
    Finish(false);
  }

private:
  void UpdateCount()
  {
    for (size_t i = 0; i < tracks.size(); ++i) tracks[i]->sequence = static_cast<int>(i) + 1;
    table.SetTracks(tracks);
    Invalidate();
  }

  Task AddAsync(std::vector<std::wstring> paths)
  {
    ++pending;
    ++imports;
    save->enabled = false;
    Invalidate();
    std::exception_ptr failure;
    try {
      std::vector<std::wstring> existing;
      for (const auto& track : tracks) existing.push_back(track->filePath);
      const PlayerSettings snapshot = settings;
      const CancelToken token = lifetime;
      ImportResult imported = co_await Background([paths, existing, snapshot, token] {
        return TrackImporter::Import(paths, existing, snapshot, token);
      });
      if (!lifetime->load()) {
        for (auto& track : imported.tracks) {
          const bool duplicate = std::any_of(tracks.begin(), tracks.end(),
            [&](const TrackPtr& t) { return EqualsIgnoreCase(t->filePath, track->filePath); });
          if (!duplicate) tracks.push_back(track);
        }
        UpdateCount();
        if (!imported.warnings.empty()) {
          MessageBoxW(hwnd, Join(imported.warnings, 12, L"\n").c_str(), L"File import notes", MB_OK | MB_ICONWARNING);
        }
      }
    }
    catch (...) {
      failure = std::current_exception();
    }
    if (failure && !lifetime->load()) {
      MessageBoxW(hwnd, AudioFileEditor::Describe(failure).c_str(), L"Cannot add files", MB_OK | MB_ICONERROR);
    }
    --imports;
    save->enabled = imports == 0;
    Invalidate();
    --pending;
  }

  const PlayerSettings& settings;
  const std::vector<std::wstring>& existingNames;
  CancelToken lifetime = NewCancelToken();
  std::vector<TrackPtr> tracks;
  FileTable table;
  EditBox* nameBox = nullptr;
  Widget* add = nullptr;
  Widget* cancel = nullptr;
  Widget* save = nullptr;
  RectF tableRect;
  float addRow = 0;
  int imports = 0;
};

// ===== Settings =====

const int SampleRates[] = { 8000, 12000, 16000, 22050, 24000, 32000, 44100, 48000, 96000, 192000 };
const int BitDepths[] = { 8, 16, 24, 32 };

// int.TryParse with the invariant integer style: optional blanks and sign, digits only.
std::optional<int> ParseInteger(const std::wstring& text)
{
  const std::wstring value = Trim(text);
  size_t i = 0;
  bool negative = false;
  if (i < value.size() && (value[i] == L'+' || value[i] == L'-')) negative = value[i++] == L'-';
  if (i == value.size()) return std::nullopt;
  long long number = 0;
  for (; i < value.size(); ++i) {
    if (value[i] < L'0' || value[i] > L'9') return std::nullopt;
    number = number * 10 + (value[i] - L'0');
    if (number > 2147483648LL) return std::nullopt;
  }
  if (negative) number = -number;
  if (number > 2147483647LL) return std::nullopt;
  return static_cast<int>(number);
}

class SettingsWindow : public ModalWindow {
public:
  explicit SettingsWindow(const PlayerSettings& playerSettings) : settings(playerSettings) {}
  SettingsChoice choice;

protected:
  const wchar_t* Title() const override { return L"WPlayer settings"; }
  Dimensions Size() const override { return { 540, 720 }; }
  void Build() override
  {
    rate = &AddEdit(0);
    SetWindowTextW(rate->hwnd, std::to_wstring(settings.rawSampleRate).c_str());
    rateDrop = &Add(WidgetType::Icon);
    rateDrop->glyph = 0xE70D;
    rateDrop->onClick = [this] {
      std::vector<std::wstring> items;
      int checked = -1;
      const std::wstring current = Trim(WindowText(rate->hwnd));
      for (int value : SampleRates) {
        if (std::to_wstring(value) == current) checked = static_cast<int>(items.size());
        items.push_back(std::to_wstring(value));
      }
      ShowMenu(*rateDrop, items, checked, [this, items](int index) {
        SetWindowTextW(rate->hwnd, items[static_cast<size_t>(index)].c_str());
      });
    };
    channels = &AddCombo({ L"Mono (1)", L"Stereo (2)" }, std::clamp(settings.rawChannels - 1, 0, 1));
    int bitsIndex = 1;
    for (int i = 0; i < 4; ++i) {
      if (BitDepths[i] == settings.rawBitsPerSample) bitsIndex = i;
    }
    bits = &AddCombo({ L"8", L"16", L"24", L"32" }, bitsIndex);
    winsap = &AddEdit(0);
    SetWindowTextW(winsap->hwnd, settings.winsapPath.c_str());
    browse = &AddButton(L"Browse...", [this] {
      auto picked = PickFiles(hwnd, L"Locate WinSap", L"WinSap executable (*.exe)", L"*.exe", false);
      if (!picked.empty()) SetWindowTextW(winsap->hwnd, picked.front().c_str());
    });
    theme = &AddCombo({ L"Follow system", L"Light", L"Dark" }, static_cast<int>(settings.theme));
    accent = &AddCombo({ L"Blue", L"Green", L"Red", L"Purple", L"Grey" }, static_cast<int>(settings.accent));
    netEase = &AddCheck(L"Also search NetEase Cloud Music for lyrics");
    netEase->active = settings.netEaseLyrics;
    cancel = &AddButton(L"Cancel", [this] { Cancel(); });
    save = &AddButton(L"Save", [this] { Accept(); });
  }
  void Arrange() override
  {
    const float line = Gfx::LineHeight(TextStyle{});
    const float headingLine = Gfx::LineHeight(Wrapped(17, true));
    const float inner = width - 40;
    float y = 20 + headingLine + 6;
    noteTop = y;
    y += TextHeight(RawNote, Wrapped(), inner) + 15;
    const float column = (inner - 20) / 3;
    columnsTop = y;
    const float boxTop = y + line + 5;
    SetFrame(*rate, { 20, boxTop, 20 + column - 26, boxTop + BoxHeight });
    rateFrame = { 20, boxTop, 20 + column, boxTop + BoxHeight };
    rateDrop->rect = { rateFrame.right - 28, boxTop + 1, rateFrame.right - 1, boxTop + BoxHeight - 1 };
    channels->rect = { 20 + column + 10, boxTop, 20 + 2 * column + 10, boxTop + BoxHeight };
    bits->rect = { 20 + 2 * column + 20, boxTop, width - 20, boxTop + BoxHeight };
    y = boxTop + BoxHeight + 25;
    winsapHeading = y;
    y += headingLine + 6;
    const float browseWidth = Gfx::Measure(browse->text, TextStyle{}).width + 26;
    browse->rect = { width - 20 - 3 - browseWidth, y + 3, width - 20 - 3, y + 3 + Metrics::ButtonHeight };
    SetFrame(*winsap, { 20, y + 3, browse->rect.left - 3 - 8, y + 3 + BoxHeight });
    y += RowPitch + 8;
    winsapNote = y;
    y += TextHeight(WinsapNote, Wrapped(), inner) + 24;
    appearanceHeading = y;
    y += headingLine + 8;
    appearanceTop = y;
    const float half = (inner - 12) / 2;
    theme->rect = { 20, y + line + 5, 20 + half, y + line + 5 + BoxHeight };
    accent->rect = { 20 + half + 12, y + line + 5, width - 20, y + line + 5 + BoxHeight };
    y += line + 5 + BoxHeight + 24;
    onlineHeading = y;
    y += headingLine + 8;
    netEase->rect = { 20, y, width - 20, y + 20 };
    onlineNote = y + 28;
    PlaceButtons({ { cancel, 85.0f }, { save, 85.0f } }, width - 20 + 3, height - 20 + 3);
  }
  void Draw(Canvas& c) override
  {
    const Palette& p = Theme::Current();
    const float line = Gfx::LineHeight(TextStyle{});
    const float headingLine = Gfx::LineHeight(Wrapped(17, true));
    const float right = width - 20;
    c.Text(L"Raw PCM format", { 20, 20, right, 20 + headingLine }, Wrapped(17, true), p.text);
    c.Text(RawNote, { 20, noteTop, right, columnsTop }, Wrapped(), p.muted);
    c.Text(L"Sample rate (Hz)", { 20, columnsTop, rateFrame.right, columnsTop + line }, TextStyle{}, p.text);
    c.Text(L"Channels", { channels->rect.left, columnsTop, channels->rect.right, columnsTop + line }, TextStyle{}, p.text);
    c.Text(L"Bit depth", { bits->rect.left, columnsTop, bits->rect.right, columnsTop + line }, TextStyle{}, p.text);
    // The editable combo's frame spans the text box and its drop-down button.
    const RectF frame = c.Snap(rateFrame);
    c.FillRound(frame, 3, p.surface);
    c.StrokeRound(frame, 3, GetFocus() == rate->hwnd ? p.accent : p.panelBorder, 1);
    c.Text(L"WinSap executable", { 20, winsapHeading, right, winsapHeading + headingLine }, Wrapped(17, true), p.text);
    c.Text(WinsapNote, { 20, winsapNote, right, appearanceHeading }, Wrapped(), p.muted);
    c.Text(L"Appearance", { 20, appearanceHeading, right, appearanceHeading + headingLine }, Wrapped(17, true), p.text);
    c.Text(L"Theme", { theme->rect.left, appearanceTop, theme->rect.right, appearanceTop + line }, TextStyle{}, p.text);
    c.Text(L"Color scheme", { accent->rect.left, appearanceTop, accent->rect.right, appearanceTop + line }, TextStyle{}, p.text);
    c.Text(L"Online lookup", { 20, onlineHeading, right, onlineHeading + headingLine }, Wrapped(17, true), p.text);
    c.Text(NetEaseNote, { 20, onlineNote, right, onlineNote + TextHeight(NetEaseNote, Wrapped(), right - 20) }, Wrapped(), p.muted);
  }
  void Shown() override { SetFocus(rate->hwnd); }
  void Accept() override
  {
    const auto value = ParseInteger(WindowText(rate->hwnd));
    if (!value || *value < 8000 || *value > 192000) {
      MessageBoxW(hwnd, L"Enter a sample rate between 8000 and 192000 Hz.", L"WPlayer", MB_OK);
      return;
    }
    std::wstring path = Trim(WindowText(winsap->hwnd));
    while (!path.empty() && path.front() == L'"') path.erase(path.begin());
    while (!path.empty() && path.back() == L'"') path.pop_back();
    const bool validPath = path.empty() || (FileExists(path) && EqualsIgnoreCase(Extension(path), L".exe"));
    if (!validPath) {
      MessageBoxW(hwnd, L"Choose an existing WinSap .exe or leave the path blank.", L"WPlayer", MB_OK);
      return;
    }
    choice.sampleRate = *value;
    choice.channels = ComboIndex(*channels) + 1;
    choice.bits = BitDepths[ComboIndex(*bits)];
    choice.winsapPath = path;
    choice.theme = static_cast<AppTheme>(ComboIndex(*theme));
    choice.accent = static_cast<AccentScheme>(ComboIndex(*accent));
    choice.netEaseLyrics = netEase->active;
    Finish(true);
  }

private:
  static constexpr const wchar_t* RawNote = L"Headerless integer PCM, little-endian; 8-bit is unsigned.\n"
    L"Applies to all .raw and .pcm files. WAV/MP3/WMA use their own format.";
  static constexpr const wchar_t* WinsapNote = L"Leave blank to find WinSap beside WPlayer or in a sibling winsap folder. "
    L"Files are sent unchanged; WinSap decides which formats it can open.";
  static constexpr const wchar_t* NetEaseNote = L"Off by default. Better coverage for Chinese songs. Uses NetEase's unofficial, "
    L"undocumented web API, which may change or stop working at any time. Only song title and artist are sent.";
  const PlayerSettings& settings;
  EditBox* rate = nullptr;
  EditBox* winsap = nullptr;
  Widget* rateDrop = nullptr;
  Widget* channels = nullptr;
  Widget* bits = nullptr;
  Widget* browse = nullptr;
  Widget* theme = nullptr;
  Widget* accent = nullptr;
  Widget* netEase = nullptr;
  Widget* cancel = nullptr;
  Widget* save = nullptr;
  RectF rateFrame;
  float noteTop = 0, columnsTop = 0, winsapHeading = 0, winsapNote = 0, appearanceHeading = 0, appearanceTop = 0;
  float onlineHeading = 0, onlineNote = 0;
};

// ===== Edit file properties =====

std::wstring CommonValue(const std::vector<TrackPtr>& tracks, std::wstring Track::*field)
{
  if (tracks.empty()) return {};
  const std::wstring& first = (*tracks.front()).*field;
  const bool same = std::all_of(tracks.begin(), tracks.end(), [&](const TrackPtr& t) { return (*t).*field == first; });
  return same ? first : std::wstring();
}

class PropertiesWindow : public ModalWindow {
public:
  PropertiesWindow(const std::vector<TrackPtr>& selected, bool closes, ApplyEdit applyEdit)
    : tracks(selected), closesPlayback(closes), apply(std::move(applyEdit)) {}

protected:
  const wchar_t* Title() const override { return title.c_str(); }
  Dimensions Size() const override { return { 580, 0 }; }
  void Build() override
  {
    const bool single = tracks.size() == 1;
    const bool tags = std::all_of(tracks.begin(), tracks.end(), [](const TrackPtr& t) { return !t->IsRaw(); });
    header = single ? tracks[0]->filePath : std::to_wstring(tracks.size()) + L" selected files";
    std::vector<std::wstring> lines;
    if (!single) lines.push_back(L"File name and Title are single-file only. Artist and Album apply the same value to every selected file.");
    if (!tags) lines.push_back(L"RAW/PCM files have no embedded tags; only a single file's name can be changed.");
    if (closesPlayback) lines.push_back(L"Saving these edits stops and closes the currently open track.");
    notes = Join(lines, lines.size(), L"\n");
    const struct {
      const wchar_t* label;
      int maxLength;
      bool enabled;
      std::wstring value;
    } specs[] = {
      { L"File name (without extension)", 200, single, single ? FileNameWithoutExtension(tracks[0]->filePath) : L"" },
      { L"Title", 4096, single && tags, single ? tracks[0]->title : L"" },
      { L"Artist", 4096, tags, CommonValue(tracks, &Track::artist) },
      { L"Album", 4096, tags, CommonValue(tracks, &Track::album) },
    };
    for (size_t i = 0; i < 4; ++i) {
      Field& field = fields[i];
      field.box = &AddEdit(specs[i].maxLength);
      SetWindowTextW(field.box->hwnd, specs[i].value.c_str());
      EnableWindow(field.box->hwnd, FALSE);
      EditBox* box = field.box;
      field.check = &AddCheck(specs[i].label);
      Widget* check = field.check;
      check->enabled = specs[i].enabled;
      check->onClick = [this, box, check] {
        EnableWindow(box->hwnd, check->active);
        UpdateSave();
        Invalidate();
      };
    }
    cancel = &AddButton(L"Cancel", [this] { Cancel(); });
    save = &AddButton(L"Save", [this] { Accept(); });
    UpdateSave();
  }
  float ContentHeight(float w) const override
  {
    const float inner = w - 40;
    float y = 20 + TextHeight(header, Wrapped(), inner) + 12 + TextHeight(Note, Wrapped(), inner) + 10;
    y += 4 * (8 + 20 + 4 + BoxHeight);
    if (!notes.empty()) y += 12 + TextHeight(notes, Wrapped(), inner);
    y += 12 + TextHeight(error, Wrapped(), inner);
    return y + 12 + RowPitch + 20;
  }
  void Arrange() override
  {
    const float inner = width - 40;
    float y = 20 + TextHeight(header, Wrapped(), inner) + 12;
    noteTop = y;
    y += TextHeight(Note, Wrapped(), inner) + 10;
    for (auto& field : fields) {
      field.check->rect = { 20, y + 8, width - 20, y + 8 + 20 };
      y += 8 + 20 + 4;
      SetFrame(*field.box, { 20, y, width - 20, y + BoxHeight });
      y += BoxHeight;
    }
    notesTop = y + 12;
    if (!notes.empty()) y += 12 + TextHeight(notes, Wrapped(), inner);
    errorTop = y + 12;
    PlaceButtons({ { cancel, 85.0f }, { save, 85.0f } }, width - 20 + 3, height - 20 + 3);
  }
  void Draw(Canvas& c) override
  {
    const Palette& p = Theme::Current();
    const float right = width - 20;
    c.Text(header, { 20, 20, right, noteTop }, Wrapped(), p.text);
    c.Text(Note, { 20, noteTop, right, fields[0].check->rect.top }, Wrapped(), p.text);
    if (!notes.empty()) c.Text(notes, { 20, notesTop, right, errorTop }, Wrapped(), p.text);
    c.Text(error, { 20, errorTop, right, height - 20 - RowPitch }, Wrapped(), errorIsStatus ? p.muted : p.error);
  }
  void Shown() override {}
  void Accept() override
  {
    if (!save->enabled || saving) return;
    Save().Detach();
  }
  void Cancel() override
  {
    if (saving) return;
    Finish(false);
  }

private:
  static constexpr const wchar_t* Note = L"Check only the fields to change. A checked, empty metadata field clears that tag. "
    L"Changes are written to the audio files, not just the playlist.";
  struct Field {
    Widget* check = nullptr;
    EditBox* box = nullptr;
  };

  void UpdateSave()
  {
    save->enabled = !saving && std::any_of(std::begin(fields), std::end(fields), [](const Field& f) { return f.check->active; });
  }

  MetadataEdit GetEdit() const
  {
    MetadataEdit edit;
    if (fields[0].check->active) edit.fileName = WindowText(fields[0].box->hwnd);
    if (fields[1].check->active) edit.title = WindowText(fields[1].box->hwnd);
    if (fields[2].check->active) edit.artist = WindowText(fields[2].box->hwnd);
    if (fields[3].check->active) edit.album = WindowText(fields[3].box->hwnd);
    return edit;
  }

  void SetBusy(bool busy)
  {
    saving = busy;
    for (auto& field : fields) {
      field.check->enabled = !busy && fieldEnabled[&field - fields];
      EnableWindow(field.box->hwnd, !busy && field.check->active);
    }
    cancel->enabled = !busy;
    UpdateSave();
    Invalidate();
  }

  void SetError(std::wstring text, bool status)
  {
    error = std::move(text);
    errorIsStatus = status;
    Fit();
    Arrange();
    Invalidate();
  }

  Task Save()
  {
    ++pending;
    const MetadataEdit edit = GetEdit();
    for (size_t i = 0; i < 4; ++i) fieldEnabled[i] = fields[i].check->enabled;
    SetBusy(true);
    SetError(L"Saving...", true);
    std::exception_ptr failure;
    try {
      co_await apply(edit, nullptr);
    }
    catch (...) {
      failure = std::current_exception();
    }
    SetBusy(false);
    if (failure) SetError(AudioFileEditor::Describe(failure), false);
    else Finish(true);
    --pending;
  }

  std::vector<TrackPtr> tracks;
  bool closesPlayback;
  ApplyEdit apply;
  std::wstring title = tracks.size() == 1 ? L"Edit file properties" : L"Edit " + std::to_wstring(tracks.size()) + L" files";
  std::wstring header;
  std::wstring notes;
  std::wstring error;
  bool errorIsStatus = false;
  Field fields[4];
  bool fieldEnabled[4]{};
  Widget* cancel = nullptr;
  Widget* save = nullptr;
  bool saving = false;
  float noteTop = 0, notesTop = 0, errorTop = 0;
};

// ===== Fetch property =====

// The status texts of an online step that ended with an exception.
struct Outcome {
  bool cancelled = false;
  bool timedOut = false;
  std::wstring message;
};

Outcome Classify(std::exception_ptr failure, const CancelToken& token)
{
  Outcome outcome;
  try {
    std::rethrow_exception(failure);
  }
  catch (const Cancelled&) {
    outcome.cancelled = token && token->load();
    outcome.timedOut = !outcome.cancelled;
  }
  catch (const TimedOut&) {
    outcome.timedOut = true;
  }
  catch (...) {
    outcome.message = AudioFileEditor::Describe(failure);
  }
  return outcome;
}

// The services named in the privacy notes; NetEase never receives the album.
std::wstring SentTo(const SongLookup& lookup)
{
  return lookup.Providers() == L"LRCLIB" ? L"LRCLIB" : L"LRCLIB (title and artist also to NetEase Cloud Music)";
}

class FetchWindow : public ModalWindow {
public:
  FetchWindow(const TrackPtr& file, SongLookup& online, ApplyEdit applyEdit) : track(file), lookup(online), apply(std::move(applyEdit)) {}
  ~FetchWindow() override { cancellation->store(true); }

protected:
  const wchar_t* Title() const override { return L"Fetch property"; }
  Dimensions Size() const override { return { 850, 790, true, 650, 500 }; }
  void Build() override
  {
    const SongQuery query = SongQuery::FromTrack(*track);
    const wchar_t* labels[] = { L"File name (without extension)", L"Title", L"Artist", L"Album" };
    const int limits[] = { 200, 256, 256, 256 };
    const std::wstring values[] = { FileNameWithoutExtension(track->filePath), query.title, query.artist, query.album };
    selecting = true;
    for (int i = 0; i < 4; ++i) {
      boxes[i] = &AddEdit(limits[i]);
      SetWindowTextW(boxes[i]->hwnd, values[i].c_str());
      checks[i] = &AddCheck(labels[i]);
      if (i > 0) {
        checks[i]->enabled = !track->IsRaw();
        checks[i]->active = !track->IsRaw();
        boxes[i]->onChange = [this] { PropertiesChanged(); };
      }
    }
    EnableWindow(boxes[0]->hwnd, FALSE);
    checks[0]->onClick = [this] {
      EnableWindow(boxes[0]->hwnd, checks[0]->active);
      Invalidate();
    };
    selecting = false;
    search = &AddButton(L"Refresh lyrics list", [this] { SearchAsync().Detach(); });
    candidates.Open(hwnd);
    lyricsList.Open(hwnd);
    preview = &AddEdit(0, ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL | WS_VSCROLL);
    lyricsCheck = &AddCheck(L"Save selected lyrics as .lrc (replaces existing sidecar)");
    lyricsCheck->active = true;
    coverCheck = &AddCheck(L"Fetch and save album picture (replaces existing front cover)");
    coverCheck->enabled = !track->IsRaw();
    cancel = &AddButton(L"Cancel", [this] { Cancel(); });
    save = &AddButton(L"Save", [this] { SaveAsync().Detach(); });
    candidates.onSelect = [this] { CandidateSelected(); };
    lyricsList.onSelect = [this] {
      const int index = lyricsList.Selected();
      const std::wstring text = index >= 0 ? lyricMatches[static_cast<size_t>(index)].song.LyricsText() : L"";
      SetWindowTextW(preview->hwnd, WithCrLf(text).c_str());
    };
  }
  void Arrange() override
  {
    const float inner = width - 36;
    const float right = width - 18;
    float y = 18;
    auto note = [&](const std::wstring& text) {
      const float top = y + 5;
      y = top + TextHeight(text, Wrapped(), inner) + 7;
      return top;
    };
    noteTops[0] = note(noteLookup);
    noteTops[1] = note(NoteChoose);
    for (int i = 0; i < 4; ++i) {
      checks[i]->rect = { 18, y + 6 + 2, 18 + 220 - 8, y + 6 + 2 + 20 };
      SetFrame(*boxes[i], { 18 + 220, y + 3, right, y + 3 + BoxHeight });
      y += RowPitch;
    }
    const float searchWidth = Gfx::Measure(search->text, TextStyle{}).width + 26;
    search->rect = { 18 + 3, y + 3, 18 + 3 + searchWidth, y + 3 + Metrics::ButtonHeight };
    y += RowPitch;
    noteTops[2] = note(propertiesLabel);
    PlaceChild(candidates, { 18, y, right, y + 95 });
    y += 95;
    noteTops[3] = note(L"Possible lyrics - select a version to preview");
    PlaceChild(lyricsList, { 18, y, right, y + 95 });
    y += 95;

    // The footer is docked: status text then the button row.
    const float footerButtons = height - 18 - RowPitch;
    statusTop = footerButtons - TextHeight(status, Wrapped(), inner);
    PlaceButtons({ { cancel, 85.0f }, { save, 85.0f } }, right + 3, height - 18 + 3);
    float below = 2 * 26;
    if (track->IsRaw()) below += 12 + TextHeight(RawNote, Wrapped(), inner);
    // Unlike 1.x's scrolling field stack, the preview takes up any shortfall.
    const float available = statusTop - 8 - y - below;
    const float previewHeight = std::max(60.0f, std::min(135.0f, available));
    SetFrame(*preview, { 18, y, right, y + previewHeight });
    y += previewHeight;
    lyricsCheck->rect = { 18, y + 3, right, y + 23 };
    coverCheck->rect = { 18, y + 29, right, y + 49 };
    y += 52;
    rawNoteTop = y + 5;
  }
  void Draw(Canvas& c) override
  {
    const Palette& p = Theme::Current();
    const float right = width - 18;
    const float inner = width - 36;
    c.Text(noteLookup, { 18, noteTops[0], right, noteTops[0] + TextHeight(noteLookup, Wrapped(), inner) }, Wrapped(), p.text);
    c.Text(NoteChoose, { 18, noteTops[1], right, noteTops[1] + TextHeight(NoteChoose, Wrapped(), inner) }, Wrapped(), p.text);
    c.Text(propertiesLabel, { 18, noteTops[2], right, noteTops[2] + 20 }, Wrapped(), p.text);
    c.Text(L"Possible lyrics - select a version to preview", { 18, noteTops[3], right, noteTops[3] + 20 }, Wrapped(), p.text);
    if (track->IsRaw()) c.Text(RawNote, { 18, rawNoteTop, right, statusTop }, Wrapped(), p.text);
    c.Text(status, { 18, statusTop, right, height - 18 - RowPitch }, Wrapped(), p.text);
  }
  void Shown() override { SearchAsync().Detach(); }
  void Cancel() override
  {
    cancellation->store(true);
    if (busy) {
      closeRequested = true;
      SetStatus(L"Cancelling; finishing any file commit already in progress...");
      return;
    }
    Finish(false);
  }

private:
  static constexpr const wchar_t* NoteChoose = L"Choose a possible match, review the values, and check only what to save. "
    L"Scores are name/duration similarity, not a guarantee. Saving stops playback if this file is currently open.";
  static constexpr const wchar_t* RawNote = L"RAW/PCM can save its file name and an .lrc sidecar, but has no embedded tags or picture storage.";

  void PlaceChild(Panel& child, const RectF& rect) const
  {
    const float s = Scale();
    child.Place(static_cast<int>(std::lround(rect.left * s)), static_cast<int>(std::lround(rect.top * s)),
      static_cast<int>(std::lround(rect.Width() * s)), static_cast<int>(std::lround(rect.Height() * s)));
  }

  void SetStatus(std::wstring text)
  {
    status = std::move(text);
    Arrange();
    Invalidate();
  }

  SongQuery Query() const
  {
    return { Trim(WindowText(boxes[1]->hwnd)), Trim(WindowText(boxes[2]->hwnd)), Trim(WindowText(boxes[3]->hwnd)), track->durationSeconds };
  }

  void ShowLyricsFor(int candidate)
  {
    lyricMatches.clear();
    std::vector<std::wstring> items;
    int selected = -1;
    for (size_t i = 0; i < matches.size(); ++i) {
      if (matches[i].song.LyricsText().empty()) continue;
      if (static_cast<int>(i) == candidate) selected = static_cast<int>(lyricMatches.size());
      lyricMatches.push_back(matches[i]);
      items.push_back(matches[i].Description());
    }
    lyricsList.SetItems(std::move(items));
    SetWindowTextW(preview->hwnd, L"");
    lyricsList.Select(selected);
  }

  void CandidateSelected()
  {
    const int index = candidates.Selected();
    if (index < 0) return;
    const SongCandidate& song = matches[static_cast<size_t>(index)].song;
    selecting = true;
    SetWindowTextW(boxes[1]->hwnd, song.title.c_str());
    SetWindowTextW(boxes[2]->hwnd, song.artist.c_str());
    SetWindowTextW(boxes[3]->hwnd, song.album.c_str());
    selecting = false;
    ShowLyricsFor(index);
  }

  void PropertiesChanged()
  {
    if (selecting) return;
    candidates.Select(-1);
    lyricMatches.clear();
    lyricsList.SetItems({});
    SetWindowTextW(preview->hwnd, L"");
    SetStatus(L"Properties changed. Refresh lyrics list to search with these values.");
  }

  void SetBusy(bool value)
  {
    busy = value;
    for (int i = 0; i < 4; ++i) {
      checks[i]->enabled = !value && (i == 0 || !track->IsRaw());
      EnableWindow(boxes[i]->hwnd, !value && (i > 0 || checks[0]->active));
    }
    search->enabled = !value;
    candidates.SetEnabled(!value);
    lyricsList.SetEnabled(!value);
    EnableWindow(preview->hwnd, !value);
    lyricsCheck->enabled = !value;
    coverCheck->enabled = !value && !track->IsRaw();
    save->enabled = !value;
    Invalidate();
  }

  void Finished()
  {
    SetBusy(false);
    if (closeRequested) Finish(false);
  }

  Task SearchAsync()
  {
    if (busy) co_return;
    ++pending;
    SetBusy(true);
    SetStatus(L"Searching " + lookup.Providers() + L"...");
    matches.clear();
    lyricMatches.clear();
    candidates.SetItems({});
    lyricsList.SetItems({});
    std::exception_ptr failure;
    try {
      const SongQuery query = Query();
      const CancelToken token = cancellation;
      SongLookup* online = &lookup;
      matches = co_await Background([online, query, token] { return online->Search(query, token); });
      std::vector<std::wstring> items;
      for (const auto& match : matches) items.push_back(match.Description());
      candidates.SetItems(std::move(items));
      ShowLyricsFor(-1);
      SetStatus(matches.empty() ? L"No candidates found. Adjust the title/artist and refresh." :
        std::to_wstring(matches.size()) + L" candidate(s). Select a match to fill its properties; nothing is saved yet.");
    }
    catch (...) {
      failure = std::current_exception();
    }
    if (failure) {
      const Outcome outcome = Classify(failure, cancellation);
      if (outcome.cancelled) SetStatus(L"Cancelled.");
      else if (outcome.timedOut) SetStatus(L"The online request timed out. Refresh to retry.");
      else SetStatus(L"Lookup failed: " + outcome.message);
    }
    Finished();
    --pending;
  }

  Task SaveAsync()
  {
    if (busy) co_return;
    ++pending;
    SetBusy(true);
    SetStatus(L"Preparing the selected changes...");
    std::exception_ptr failure;
    bool saved = false;
    try {
      std::optional<std::wstring> lyrics;
      const int lyric = lyricsList.Selected();
      if (lyricsCheck->active && lyric >= 0) lyrics = lyricMatches[static_cast<size_t>(lyric)].song.LyricsText();
      std::optional<std::string> artwork;
      if (coverCheck->active) {
        const SongQuery query = Query();
        SongCandidate song;
        song.title = query.title;
        song.artist = query.artist;
        song.album = query.album;
        song.duration = query.duration;
        const CancelToken token = cancellation;
        SongLookup* online = &lookup;
        artwork = co_await Background([online, song, token] { return online->GetCover(song, token); });
        if (!artwork) throw AppError(L"No exact album/artist cover was found. Uncheck the picture option to save other changes.");
      }
      MetadataEdit edit;
      if (checks[0]->active) edit.fileName = WindowText(boxes[0]->hwnd);
      if (checks[1]->active) edit.title = WindowText(boxes[1]->hwnd);
      if (checks[2]->active) edit.artist = WindowText(boxes[2]->hwnd);
      if (checks[3]->active) edit.album = WindowText(boxes[3]->hwnd);
      edit.replaceLyrics = lyrics.has_value();
      edit.replaceArtwork = artwork.has_value();
      edit.lyrics = std::move(lyrics);
      edit.artwork = std::move(artwork);
      co_await apply(std::move(edit), cancellation);
      saved = true;
    }
    catch (...) {
      failure = std::current_exception();
    }
    if (failure) {
      const Outcome outcome = Classify(failure, cancellation);
      if (outcome.cancelled) SetStatus(L"Cancelled.");
      else if (outcome.timedOut) SetStatus(L"The online request timed out. No changes were saved.");
      else SetStatus(L"Save failed: " + outcome.message);
    }
    if (saved) {
      busy = false;
      Finish(true);
    }
    else {
      Finished();
    }
    --pending;
  }

  TrackPtr track;
  SongLookup& lookup;
  const std::wstring noteLookup = L"Online lookup is only run on request. Song title, artist and album are sent to " + SentTo(lookup) +
    L"; duration is compared locally. picture lookup uses MusicBrainz / Cover Art Archive. No audio or full paths are uploaded.";
  const std::wstring propertiesLabel = L"Possible properties (" + lookup.Providers() + L")";
  ApplyEdit apply;
  CancelToken cancellation = NewCancelToken();
  std::vector<SongMatch> matches;
  std::vector<SongMatch> lyricMatches;
  EditBox* boxes[4]{};
  Widget* checks[4]{};
  EditBox* preview = nullptr;
  Widget* search = nullptr;
  Widget* lyricsCheck = nullptr;
  Widget* coverCheck = nullptr;
  Widget* cancel = nullptr;
  Widget* save = nullptr;
  TextList candidates;
  TextList lyricsList;
  std::wstring status;
  float noteTops[4]{};
  float statusTop = 0, rawNoteTop = 0;
  bool selecting = false;
  bool busy = false;
  bool closeRequested = false;
};

// ===== Fetch playlist properties =====

class PlaylistFetchWindow : public ModalWindow {
public:
  PlaylistFetchWindow(const std::vector<TrackPtr>& list, SongLookup& online, ApplyTrackEdit applyEdit)
    : tracks(list), lookup(online), apply(std::move(applyEdit)) {}
  ~PlaylistFetchWindow() override { cancellation->store(true); }

protected:
  const wchar_t* Title() const override { return L"Fetch playlist properties"; }
  Dimensions Size() const override { return { 790, 490, true, 580, 350 }; }
  void Build() override
  {
    intro = L"Look up " + std::to_wstring(tracks.size()) + L" file(s) in this playlist? This sends song names, artists and albums "
      L"to " + SentTo(lookup) + L", with MusicBrainz / Cover Art Archive used for missing pictures; duration is compared locally. "
      L"Audio and full paths are never uploaded.\n\n"
      L"Only an unambiguous exact title/artist match within 3 seconds is saved. Known albums must also match. "
      L"Unknown artists and ambiguous results need individual review. File names, existing lyrics and artwork are preserved. "
      L"Saving the currently open file stops playback. Cancellation keeps completed files.";
    close = &AddButton(L"Close", [this] { Cancel(); });
    start = &AddButton(L"Fetch confident matches", [this] { RunAsync().Detach(); });
    results.Open(hwnd);
  }
  void Arrange() override
  {
    const float inner = width - 36;
    const float right = width - 18;
    statusTop = 18 + TextHeight(intro, Wrapped(), inner) + 10;
    const float resultsTop = statusTop + TextHeight(status, Wrapped(), inner) + 10;
    PlaceButtons({ { close, 85.0f }, { start, 170.0f } }, right + 3, height - 18 + 3);
    const float bottom = std::max(resultsTop + 20, height - 18 - RowPitch);
    const float s = Scale();
    results.Place(static_cast<int>(std::lround(18 * s)), static_cast<int>(std::lround(resultsTop * s)),
      static_cast<int>(std::lround(inner * s)), static_cast<int>(std::lround((bottom - resultsTop) * s)));
  }
  void Draw(Canvas& c) override
  {
    const Palette& p = Theme::Current();
    const float right = width - 18;
    c.Text(intro, { 18, 18, right, statusTop }, Wrapped(), p.text);
    c.Text(status, { 18, statusTop, right, statusTop + TextHeight(status, Wrapped(), width - 36) }, Wrapped(), p.text);
  }
  void Cancel() override
  {
    cancellation->store(true);
    if (busy) {
      closeRequested = true;
      SetStatus(L"Cancelling; finishing any file commit already in progress...");
      return;
    }
    Finish(false);
  }

private:
  void SetStatus(std::wstring text)
  {
    status = std::move(text);
    Arrange();
    Invalidate();
  }

  struct Existing {
    LyricsDocument lyrics;
    bool picture = false;
    bool embeddedLyrics = false;
    bool sidecar = false;
  };

  Task Delay(int milliseconds)
  {
    const CancelToken token = cancellation;
    co_await Background([token, milliseconds] {
      for (int waited = 0; waited < milliseconds; waited += 10) {
        ThrowIfCancelled(token);
        Sleep(10);
      }
      ThrowIfCancelled(token);
    });
  }

  Task RunAsync()
  {
    if (busy) co_return;
    ++pending;
    busy = true;
    start->enabled = false;
    close->text = L"Cancel";
    int updated = 0, skipped = 0, errors = 0, pictureWarnings = 0;
    results.SetItems({});
    bool cancelled = false;
    std::vector<TrackPtr> unique;
    for (const auto& track : tracks) {
      const bool seen = std::any_of(unique.begin(), unique.end(), [&](const TrackPtr& t) { return EqualsIgnoreCase(t->filePath, track->filePath); });
      if (!seen) unique.push_back(track);
    }
    const CancelToken token = cancellation;
    SongLookup* online = &lookup;
    for (const auto& track : unique) {
      if (token->load()) {
        cancelled = true;
        break;
      }
      SetStatus(L"Looking up " + track->FileName() + L"...");
      std::exception_ptr failure;
      try {
        const SongQuery query = SongQuery::FromTrack(*track);
        const auto ranked = co_await Background([online, query, token] { return online->Search(query, token); });
        const std::optional<SongCandidate> song = SongMatching::Automatic(query, ranked);
        if (!song) {
          ++skipped;
          results.Append(track->FileName() + L": skipped - no confident, unambiguous match. Use Fetch property to review.");
        }
        else {
          const std::wstring path = track->filePath;
          const bool raw = track->IsRaw();
          const Existing existing = co_await Background([path, raw, token] {
            Existing found;
            found.lyrics = Lyrics::Load(path, token);
            if (!found.lyrics.warning.empty()) throw AppError(found.lyrics.warning);
            if (!raw) {
              found.picture = !Tags::ReadPictures(path).empty();
              found.embeddedLyrics = !Trim(Lyrics::ReadEmbedded(path)).empty();
            }
            found.sidecar = FileExists(ChangeExtension(path, L".lrc"));
            return found;
          });
          std::optional<std::wstring> lyrics;
          const bool noLyrics = !existing.sidecar && !existing.embeddedLyrics && existing.lyrics.lines.empty();
          if (noLyrics && !song->LyricsText().empty()) lyrics = song->LyricsText();
          std::optional<std::string> artwork;
          std::wstring pictureNote;
          if (!raw && !existing.picture) {
            std::exception_ptr pictureFailure;
            const SongCandidate candidate = *song;
            try {
              artwork = co_await Background([online, candidate, token] { return online->GetCover(candidate, token); });
              if (!artwork) pictureNote = L"; no exact cover available";
            }
            catch (...) {
              pictureFailure = std::current_exception();
            }
            if (pictureFailure) {
              const Outcome outcome = Classify(pictureFailure, token);
              if (outcome.cancelled) std::rethrow_exception(pictureFailure);
              pictureNote = outcome.timedOut ? L"; picture lookup timed out" : L"; picture lookup failed: " + outcome.message;
            }
          }
          if (raw && !lyrics) {
            ++skipped;
            results.Append(track->FileName() + L": skipped - RAW has no tags and no new lyrics were found.");
          }
          else {
            MetadataEdit edit;
            if (!raw) {
              edit.title = song->title;
              edit.artist = song->artist;
              edit.album = song->album;
              edit.artwork = std::move(artwork);
            }
            edit.lyrics = std::move(lyrics);
            co_await apply(track, std::move(edit), token);
            ++updated;
            if (!pictureNote.empty()) ++pictureWarnings;
            results.Append(track->FileName() + L": updated" + pictureNote);
          }
        }
      }
      catch (...) {
        failure = std::current_exception();
      }
      if (failure) {
        const Outcome outcome = Classify(failure, token);
        if (outcome.cancelled) {
          cancelled = true;
          break;
        }
        ++errors;
        results.Append(track->FileName() + (outcome.timedOut ? L": lookup timed out." : L": failed - " + outcome.message));
      }
      std::exception_ptr delayFailure;
      try {
        co_await Delay(250);
      }
      catch (...) {
        delayFailure = std::current_exception();
      }
      if (delayFailure) {
        cancelled = true;
        break;
      }
    }
    if (cancelled) {
      SetStatus(L"Cancelled: " + std::to_wstring(updated) + L" completed file(s) kept, " + std::to_wstring(skipped) + L" skipped, " +
        std::to_wstring(errors) + L" failed.");
    }
    else {
      SetStatus(std::to_wstring(updated) + L" updated, " + std::to_wstring(skipped) + L" skipped, " + std::to_wstring(errors) +
        L" failed; " + std::to_wstring(pictureWarnings) + L" picture warning(s). No files were renamed.");
    }
    busy = false;
    close->text = L"Close";
    Invalidate();
    if (closeRequested) Finish(false);
    --pending;
  }

  std::vector<TrackPtr> tracks;
  SongLookup& lookup;
  ApplyTrackEdit apply;
  CancelToken cancellation = NewCancelToken();
  std::wstring intro;
  std::wstring status;
  TextList results;
  Widget* close = nullptr;
  Widget* start = nullptr;
  float statusTop = 0;
  bool busy = false;
  bool closeRequested = false;
};

} // namespace

// ===== Entry points =====

std::vector<std::wstring> PickFiles(HWND owner, const wchar_t* title, const wchar_t* filterName, const wchar_t* pattern, bool multiple)
{
  std::vector<std::wstring> paths;
  ComPtr<IFileOpenDialog> dialog;
  const HRESULT created = CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dialog));
  if (FAILED(created)) return paths;
  FILEOPENDIALOGOPTIONS options = 0;
  dialog->GetOptions(&options);
  options |= FOS_FORCEFILESYSTEM | FOS_FILEMUSTEXIST | FOS_PATHMUSTEXIST | (multiple ? FOS_ALLOWMULTISELECT : 0);
  dialog->SetOptions(options);
  dialog->SetTitle(title);
  const COMDLG_FILTERSPEC filter{ filterName, pattern };
  dialog->SetFileTypes(1, &filter);
  const HRESULT shown = dialog->Show(owner);
  if (FAILED(shown)) return paths;
  ComPtr<IShellItemArray> items;
  const HRESULT got = dialog->GetResults(&items);
  if (FAILED(got)) return paths;
  DWORD count = 0;
  items->GetCount(&count);
  for (DWORD i = 0; i < count; ++i) {
    ComPtr<IShellItem> item;
    if (FAILED(items->GetItemAt(i, &item))) continue;
    PWSTR path = nullptr;
    const HRESULT named = item->GetDisplayName(SIGDN_FILESYSPATH, &path);
    if (SUCCEEDED(named) && path) paths.emplace_back(path);
    CoTaskMemFree(path);
  }
  return paths;
}

std::optional<std::wstring> RenamePlaylist(HWND owner, const std::wstring& current)
{
  NameWindow window(current);
  const bool accepted = window.Run(owner);
  if (!accepted) return std::nullopt;
  return window.value;
}

std::optional<NewPlaylist> CreatePlaylist(HWND owner, const PlayerSettings& settings, const std::vector<std::wstring>& existingNames)
{
  PlaylistWindow window(settings, existingNames);
  const bool accepted = window.Run(owner);
  if (!accepted) return std::nullopt;
  return window.result;
}

std::optional<SettingsChoice> EditSettings(HWND owner, const PlayerSettings& settings)
{
  SettingsWindow window(settings);
  const bool accepted = window.Run(owner);
  if (!accepted) return std::nullopt;
  return window.choice;
}

bool EditFileProperties(HWND owner, const std::vector<TrackPtr>& tracks, bool closesPlayback, ApplyEdit apply)
{
  PropertiesWindow window(tracks, closesPlayback, std::move(apply));
  return window.Run(owner);
}

bool FetchProperty(HWND owner, const TrackPtr& track, SongLookup& lookup, ApplyEdit apply)
{
  FetchWindow window(track, lookup, std::move(apply));
  return window.Run(owner);
}

void FetchPlaylist(HWND owner, const std::vector<TrackPtr>& tracks, SongLookup& lookup, ApplyTrackEdit apply)
{
  PlaylistFetchWindow window(tracks, lookup, std::move(apply));
  window.Run(owner);
}

} // namespace wplayer::Dialogs
