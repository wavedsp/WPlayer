/************************************************************************
 *
 *  WPlayer - Painted panels
 *
 *  FILE:      panel.cpp
 *
 *  PURPOSE:   Window procedure, mouse tracking, tooltips and the widget
 *             painter that reproduces the 1.x control templates from
 *             App.xaml and MainWindow.xaml (colours, radii, hover and
 *             pressed states, disabled opacity 0.4).
 *
 *  Update:    2026.11 Native Win32 port (2.0.0)
 *
 ************************************************************************/

#include "panel.h"

#include <commctrl.h>
#include <windowsx.h>

#include <algorithm>
#include <cmath>
#include <map>

namespace wplayer {

namespace {

constexpr wchar_t ClassName[] = L"WPlayerPanel";

// The solid transport shapes from App.xaml's TransportButton template (24x24 box).
const char* TransportPath(wchar_t glyph)
{
  switch (glyph) {
  case 0xE768: return "M7 3 L21 12 L7 21 Z";
  case 0xE769: return "M5 4 H10 V20 H5 Z M14 4 H19 V20 H14 Z";
  case 0xE71A: return "M6 5 H18 A1 1 0 0 1 19 6 V18 A1 1 0 0 1 18 19 H6 A1 1 0 0 1 5 18 V6 A1 1 0 0 1 6 5 Z";
  case 0xE892: return "M4 4 H7 V20 H4 Z M8 12 L20 4 V20 Z";
  case 0xE893: return "M4 4 L16 12 L4 20 Z M17 4 H20 V20 H17 Z";
  case 0xEB9E: return "M2 12 L11 4 V20 Z M12 12 L21 4 V20 Z";
  case 0xEB9D: return "M3 4 L12 12 L3 20 Z M13 4 L22 12 L13 20 Z";
  case 0xE767: return "M3 9 H7 L12 5 V19 L7 15 H3 Z M15.89 8.11 A5.5 5.5 0 0 1 15.89 15.89 L14.83 14.83 A4 4 0 0 0 14.83 9.17 Z "
                      "M18.11 4.72 A9.5 9.5 0 0 1 18.11 19.28 L17.14 18.13 A8 8 0 0 0 17.14 5.87 Z";
  case 0xE74F: return "M3 9 H7 L12 5 V19 L7 15 H3 Z M15.1 9.9 L16.5 8.5 L21.5 13.5 L20.1 14.9 Z M20.1 8.5 L21.5 9.9 L16.5 14.9 L15.1 13.5 Z";
  default: return nullptr;
  }
}

ID2D1PathGeometry* TransportShape(wchar_t glyph)
{
  // Never released, as the factory in graphics.cpp.
  static auto& shapes = *new std::map<wchar_t, ComPtr<ID2D1PathGeometry>>;
  auto found = shapes.find(glyph);
  if (found != shapes.end()) return found->second.Get();
  const char* data = TransportPath(glyph);
  ComPtr<ID2D1PathGeometry> shape = data ? Gfx::Path(data) : nullptr;
  shapes.emplace(glyph, shape);
  return shape.Get();
}

ID2D1PathGeometry* ComboChevron()
{
  static ComPtr<ID2D1PathGeometry> chevron;
  if (!chevron) {
    ComPtr<ID2D1GeometrySink> sink;
    Gfx::Factory()->CreatePathGeometry(&chevron);
    chevron->Open(&sink);
    sink->BeginFigure({ 0, 0 }, D2D1_FIGURE_BEGIN_HOLLOW);
    sink->AddLine({ 4, 4 });
    sink->AddLine({ 8, 0 });
    sink->EndFigure(D2D1_FIGURE_END_OPEN);
    sink->Close();
  }
  return chevron.Get();
}

void RegisterPanelClass()
{
  static bool registered = false;
  if (registered) return;
  WNDCLASSEXW wc{ sizeof(wc) };
  wc.style = CS_DBLCLKS;
  wc.lpfnWndProc = DefWindowProcW;
  wc.hInstance = GetModuleHandleW(nullptr);
  wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
  wc.lpszClassName = ClassName;
  RegisterClassExW(&wc);
  registered = true;
}

Rgba ToneColor(Tone tone, const Palette& p)
{
  switch (tone) {
  case Tone::Muted: return p.muted;
  case Tone::Accent: return p.accentText;
  default: return p.text;
  }
}

} // namespace

double SliderValueAt(const Widget& slider, float x)
{
  const float start = slider.rect.left + 14;
  const float range = std::max(1.0f, slider.rect.Width() - 28);
  const double fraction = std::clamp(static_cast<double>(x - start) / range, 0.0, 1.0);
  double value = slider.minimum + fraction * (slider.maximum - slider.minimum);
  if (slider.snapToInteger) value = std::round(value);
  return std::clamp(value, slider.minimum, slider.maximum);
}

float SliderThumbX(const Widget& slider)
{
  const double span = slider.maximum - slider.minimum;
  const double fraction = span > 0 ? std::clamp((slider.value - slider.minimum) / span, 0.0, 1.0) : 0.0;
  return slider.rect.left + 14 + static_cast<float>(fraction) * std::max(0.0f, slider.rect.Width() - 28);
}

Panel::~Panel()
{
  if (tooltip) DestroyWindow(tooltip);
  if (hwnd) {
    SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
    DestroyWindow(hwnd);
  }
}

/*****************************************************************************
 * Panel::Create
 *
 * The class uses DefWindowProc until the instance pointer is attached,
 * then switches to Procedure; no message before that needs handling.
 *
 *****************************************************************************/
HWND Panel::Create(HWND parent, DWORD style, DWORD exStyle)
{
  RegisterPanelClass();
  hwnd = CreateWindowExW(exStyle, ClassName, L"", style, 0, 0, 0, 0, parent, nullptr, GetModuleHandleW(nullptr), nullptr);
  if (!hwnd) throw AppError(L"A WPlayer window could not be created: " + SystemMessage(GetLastError()));
  canvas = Canvas(hwnd);
  SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(this));
  SetWindowLongPtrW(hwnd, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(&Procedure));
  return hwnd;
}

void Panel::Invalidate() const
{
  if (hwnd) InvalidateRect(hwnd, nullptr, FALSE);
}

float Panel::Scale() const
{
  return hwnd ? GetDpiForWindow(hwnd) / 96.0f : 1.0f;
}

void Panel::Place(int x, int y, int w, int h) const
{
  SetWindowPos(hwnd, nullptr, x, y, std::max(0, w), std::max(0, h), SWP_NOZORDER | SWP_NOACTIVATE);
}

void Panel::ThemeChanged()
{
  if (tooltip) Theme::StyleScrollbars(tooltip);
  Invalidate();
}

Widget& Panel::Add(WidgetType type)
{
  widgets.push_back(std::make_unique<Widget>());
  widgets.back()->type = type;
  return *widgets.back();
}

Widget* Panel::HitTest(float x, float y) const
{
  for (auto it = widgets.rbegin(); it != widgets.rend(); ++it) {
    Widget* widget = it->get();
    if (widget->visible && widget->rect.Contains(x, y)) return widget;
  }
  return nullptr;
}

bool Panel::OnMessage(UINT, WPARAM, LPARAM, LRESULT&)
{
  return false;
}

void Panel::OnFinger(float, bool)
{
}

/*****************************************************************************
 * Panel::Gesture
 *
 * One finger moves a list with its contents; Windows by itself only turns
 * the drag into scrollbar lines. A drag that starts sideways stays a mouse
 * drag, which reorders rows, and so does any drag in a list that fits.
 *
 *****************************************************************************/
bool Panel::Gesture(UINT message, LPARAM lParam)
{
  if (message == WM_GESTURENOTIFY) {
    GESTURECONFIG pan{ GID_PAN, 0, GC_PAN };
    if (GetWindowLongPtrW(hwnd, GWL_STYLE) & WS_VSCROLL) {
      pan.dwWant = GC_PAN | GC_PAN_WITH_SINGLE_FINGER_VERTICALLY | GC_PAN_WITH_GUTTER | GC_PAN_WITH_INERTIA;
      pan.dwBlock = GC_PAN_WITH_SINGLE_FINGER_HORIZONTALLY;
    }
    SetGestureConfig(hwnd, 0, 1, &pan, sizeof(pan));
    return false;
  }
  const auto handle = reinterpret_cast<HGESTUREINFO>(lParam);
  GESTUREINFO info{ sizeof(info) };
  if (!GetGestureInfo(handle, &info) || info.dwID != GID_PAN) return false;
  CloseGestureInfoHandle(handle);
  if (info.dwFlags & GF_BEGIN) fingerY = info.ptsLocation.y;
  const LONG moved = info.ptsLocation.y - fingerY;
  fingerY = info.ptsLocation.y;
  OnFinger(ToDip(moved), (info.dwFlags & GF_END) != 0);
  return true;
}

LRESULT CALLBACK Panel::Procedure(HWND window, UINT message, WPARAM wParam, LPARAM lParam)
{
  auto* panel = reinterpret_cast<Panel*>(GetWindowLongPtrW(window, GWLP_USERDATA));
  if (!panel) return DefWindowProcW(window, message, wParam, lParam);
  return panel->Dispatch(message, wParam, lParam);
}

LRESULT Panel::Dispatch(UINT message, WPARAM wParam, LPARAM lParam)
{
  LRESULT result = 0;
  const bool handled = OnMessage(message, wParam, lParam, result);
  if (handled) return result;
  switch (message) {
  case WM_GESTURENOTIFY:
  case WM_GESTURE:
    if (Gesture(message, lParam)) return 0;
    break;
  case WM_ERASEBKGND:
    return 1;
  case WM_PAINT: {
    PAINTSTRUCT ps;
    BeginPaint(hwnd, &ps);
    const bool ready = canvas.Begin();
    if (ready) {
      OnPaint(canvas);
      canvas.End();
    }
    EndPaint(hwnd, &ps);
    return 0;
  }
  case WM_PRINTCLIENT: {
    // Lets PrintWindow and window animations see the Direct2D content.
    const bool ready = canvas.BeginPrint(reinterpret_cast<HDC>(wParam));
    if (ready) {
      OnPaint(canvas);
      canvas.End();
    }
    return 0;
  }
  case WM_SIZE:
    width = ToDip(LOWORD(lParam));
    height = ToDip(HIWORD(lParam));
    canvas.Resize();
    OnLayout();
    Invalidate();
    return 0;
  case WM_MOUSEMOVE: {
    if (!tracking) {
      TRACKMOUSEEVENT track{ sizeof(track), TME_LEAVE, hwnd, 0 };
      tracking = TrackMouseEvent(&track) != FALSE;
    }
    const float x = ToDip(GET_X_LPARAM(lParam));
    const float y = ToDip(GET_Y_LPARAM(lParam));
    if (pressed && pressed->dragging) SlideTo(*pressed, x);
    SetHot(HitTest(x, y));
    return 0;
  }
  case WM_MOUSELEAVE:
    tracking = false;
    SetHot(nullptr);
    return 0;
  case WM_LBUTTONDOWN:
  case WM_LBUTTONDBLCLK: {
    const float x = ToDip(GET_X_LPARAM(lParam));
    const float y = ToDip(GET_Y_LPARAM(lParam));
    Widget* widget = HitTest(x, y);
    if (!widget || !widget->enabled || widget->type == WidgetType::Region) return 0;
    pressed = widget;
    SetCapture(hwnd);
    if (widget->type == WidgetType::Slider) {
      const float thumb = SliderThumbX(*widget);
      widget->dragOffset = std::abs(x - thumb) <= 7 ? x - thumb : 0;
      widget->dragging = true;
      SlideTo(*widget, x);
    }
    Invalidate();
    return 0;
  }
  case WM_LBUTTONUP: {
    if (!pressed) return 0;
    Widget* widget = pressed;
    const float x = ToDip(GET_X_LPARAM(lParam));
    const float y = ToDip(GET_Y_LPARAM(lParam));
    if (widget->dragging) {
      SlideTo(*widget, x);
      EndSlide();
      ReleaseCapture();
      return 0;
    }
    pressed = nullptr;
    ReleaseCapture();
    Invalidate();
    const bool inside = widget->visible && widget->enabled && widget->rect.Contains(x, y);
    if (inside && widget->type == WidgetType::Check) widget->active = !widget->active;
    if (inside && widget->onClick) widget->onClick();
    return 0;
  }
  case WM_CAPTURECHANGED:
    if (pressed && pressed->dragging) EndSlide();
    pressed = nullptr;
    Invalidate();
    return 0;
  case WM_MOUSEWHEEL: {
    POINT point{ GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) };
    ScreenToClient(hwnd, &point);
    Widget* widget = HitTest(ToDip(point.x), ToDip(point.y));
    const int delta = GET_WHEEL_DELTA_WPARAM(wParam);
    if (widget && widget->enabled && widget->onWheel && delta != 0) {
      widget->onWheel(delta > 0 ? 1 : -1);
      return 0;
    }
    break;
  }
  case WM_DPICHANGED_AFTERPARENT:
    canvas.Resize();
    OnLayout();
    Invalidate();
    return 0;
  }
  return DefWindowProcW(hwnd, message, wParam, lParam);
}

void Panel::SetHot(Widget* widget)
{
  if (widget == hot) return;
  hot = widget;
  UpdateTooltip();
  Invalidate();
}

void Panel::SlideTo(Widget& slider, float x)
{
  const double value = SliderValueAt(slider, x - slider.dragOffset);
  if (value == slider.value) return;
  slider.value = value;
  if (slider.onChange) slider.onChange(value);
  Invalidate();
}

void Panel::EndSlide()
{
  Widget* slider = pressed;
  pressed = nullptr;
  if (!slider || !slider->dragging) return;
  slider->dragging = false;
  Invalidate();
  if (slider->onRelease) slider->onRelease();
}

void Panel::RefreshTooltip()
{
  UpdateTooltip();
}

/*****************************************************************************
 * Panel::UpdateTooltip
 *
 * One tool per panel whose rectangle follows the hot widget; changing the
 * rectangle restarts the initial delay like WPF's per-element tooltips.
 * The tooltip window is created on first need to keep startup lean.
 *
 *****************************************************************************/
void Panel::UpdateTooltip()
{
  const std::wstring text = hot ? hot->tooltip : std::wstring();
  if (!tooltip) {
    if (text.empty()) return;
    tooltip = CreateWindowExW(WS_EX_TOPMOST, TOOLTIPS_CLASSW, nullptr, WS_POPUP | TTS_NOPREFIX | TTS_ALWAYSTIP,
      CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT, hwnd, nullptr, GetModuleHandleW(nullptr), nullptr);
    if (!tooltip) return;
    TTTOOLINFOW info{ sizeof(info) };
    info.uFlags = TTF_SUBCLASS;
    info.hwnd = hwnd;
    info.uId = 1;
    info.lpszText = const_cast<wchar_t*>(L"");
    SendMessageW(tooltip, TTM_ADDTOOLW, 0, reinterpret_cast<LPARAM>(&info));
    SendMessageW(tooltip, TTM_SETMAXTIPWIDTH, 0, 900);
    Theme::StyleScrollbars(tooltip);
  }
  TTTOOLINFOW info{ sizeof(info) };
  info.hwnd = hwnd;
  info.uId = 1;
  info.uFlags = TTF_SUBCLASS;
  if (hot && !text.empty()) {
    const float s = Scale();
    info.rect = { static_cast<LONG>(hot->rect.left * s), static_cast<LONG>(hot->rect.top * s),
      static_cast<LONG>(hot->rect.right * s), static_cast<LONG>(hot->rect.bottom * s) };
  }
  info.lpszText = const_cast<wchar_t*>(text.c_str());
  SendMessageW(tooltip, TTM_POP, 0, 0);
  SendMessageW(tooltip, TTM_NEWTOOLRECTW, 0, reinterpret_cast<LPARAM>(&info));
  SendMessageW(tooltip, TTM_UPDATETIPTEXTW, 0, reinterpret_cast<LPARAM>(&info));
  SendMessageW(tooltip, TTM_ACTIVATE, text.empty() ? FALSE : TRUE, 0);
}

void Panel::DrawWidgets(Canvas& c) const
{
  for (const auto& widget : widgets) {
    if (widget->visible) DrawWidget(c, *widget);
  }
}

/*****************************************************************************
 * Panel::DrawWidget
 *
 * One painter per App.xaml / MainWindow.xaml control template.
 *
 *****************************************************************************/
void Panel::DrawWidget(Canvas& c, const Widget& w) const
{
  const Palette& p = Theme::Current();
  const bool isHot = hot == &w && w.enabled;
  const bool isPressed = pressed == &w && isHot;
  const RectF r = c.Snap(w.rect);
  const float opacity = !w.enabled ? 0.4f : 1.0f;
  TextStyle text;
  text.align = DWRITE_TEXT_ALIGNMENT_CENTER;
  TextStyle icon;
  icon.font = TextFont::Icon;
  icon.size = 16;
  icon.align = DWRITE_TEXT_ALIGNMENT_CENTER;
  icon.ellipsis = false;

  switch (w.type) {
  case WidgetType::Button: {
    const float face = isPressed ? 0.75f : opacity;
    c.FillRound(r, 3, isHot ? p.controlHover : p.surface, face);
    c.StrokeRound(r, 3, p.panelBorder, 1, face);
    c.Text(w.text, r, text, ToneColor(w.tone, p), face);
    break;
  }
  case WidgetType::Icon: {
    const float face = isPressed ? 0.75f : opacity;
    if (isHot) c.FillRound(r, 3, p.controlHover, face);
    c.Text(std::wstring(1, w.glyph), r, icon, ToneColor(w.tone, p), face);
    break;
  }
  case WidgetType::Transport: {
    if (isPressed) c.FillRound(r, 3, p.selection, opacity);
    else if (isHot) c.FillRound(r, 3, p.controlHover, opacity);
    ID2D1PathGeometry* shape = TransportShape(w.glyph);
    if (shape) {
      const float cx = (r.left + r.right) / 2, cy = (r.top + r.bottom) / 2;
      c.Shape(shape, c.Snap(RectF{ cx - 8, cy - 8, cx + 8, cy + 8 }), p.accentText, opacity);
    }
    else {
      c.Text(std::wstring(1, w.glyph), r, icon, p.accentText, opacity);
    }
    break;
  }
  case WidgetType::Kind: {
    Rgba foreground = p.muted;
    if (w.active) {
      c.Shadow(r, 6, 0.25f);
      c.FillRound(r, 6, p.surface);
      foreground = p.accentText;
    }
    else if (isHot) {
      c.FillRound(r, 6, p.controlHover);
      foreground = p.text;
    }
    TextStyle kind = text;
    kind.semibold = w.active;
    c.Text(w.text, r, kind, foreground, opacity);
    break;
  }
  case WidgetType::Tab: {
    if (w.active) c.Fill(r, p.surface);
    else if (isHot) c.Fill(r, p.controlHover);
    if (w.active) c.Fill({ r.left, r.top, r.right, r.top + c.Snap(3) }, p.accentText);
    const Rgba foreground = w.active || isHot ? p.text : p.muted;
    TextStyle iconStyle = icon;
    iconStyle.size = Metrics::Font;
    TextStyle label;
    const float glyphWidth = Gfx::Measure(L"\xE8B7", iconStyle).width;
    const float available = std::max(0.0f, r.Width() - 12 - glyphWidth - 5);
    const float textWidth = std::min(available, Gfx::Measure(w.text, label).width);
    const float start = r.left + std::max(6.0f, (r.Width() - glyphWidth - 5 - textWidth) / 2);
    const RectF content{ start, r.top + 3 + 4, start + glyphWidth, r.bottom - 5 };
    c.Text(L"\xE8B7", content, iconStyle, w.active ? p.accentText : foreground, opacity);
    c.Text(w.text, { content.right + 5, content.top, content.right + 5 + textWidth + 1, content.bottom }, label, foreground, opacity);
    break;
  }
  case WidgetType::Slider: {
    const float cy = c.Snap((r.top + r.bottom) / 2);
    const RectF track{ r.left + 7, cy - 2, r.right - 7, cy + 2 };
    c.FillRound(track, 2, p.panelBorder, opacity);
    const float thumb = SliderThumbX(w);
    c.FillRound({ track.left, track.top, thumb, track.bottom }, 2, p.accentText, opacity);
    const float marker = w.dragging ? 3.0f : isHot ? 5.0f : 4.0f;
    c.FillEllipse(thumb, cy, 7, p.surface, opacity);
    c.StrokeEllipse(thumb, cy, 6.5f, p.panelBorder, 1, opacity);
    c.FillEllipse(thumb, cy, marker, p.accentText, opacity);
    break;
  }
  case WidgetType::Combo: {
    const bool open = w.active;
    c.FillRound(r, 3, p.surface, opacity);
    c.StrokeRound(r, 3, isHot || open ? p.accent : p.panelBorder, 1, opacity);
    TextStyle left;
    c.Text(w.text, r.Inset(7, 3, 28, 3), left, p.text, opacity);
    const float cy = (r.top + r.bottom) / 2;
    const D2D1_MATRIX_3X2_F at = D2D1::Matrix3x2F::Translation(r.right - 9 - 8, cy - 2);
    c.StrokeShape(ComboChevron(), at, p.text, 1.5f, opacity);
    break;
  }
  case WidgetType::Expander: {
    const Rgba card = isHot ? p.controlHover : p.surface;
    c.FillRound(r, 4, card);
    c.StrokeRound(r, 4, p.panelBorder, 1, 0.8f);
    TextStyle left;
    c.Text(w.text, r.Inset(12, 0, 44, 0), left, p.text);
    TextStyle chevron = icon;
    chevron.size = 12;
    c.Text(w.active ? L"\xE70E" : L"\xE70D", { r.right - 30, r.top, r.right - 6, r.bottom }, chevron, p.text);
    break;
  }
  case WidgetType::Check: {
    const float cy = (r.top + r.bottom) / 2;
    const RectF box = c.Snap(RectF{ r.left, cy - 8, r.left + 16, cy + 8 });
    if (w.active) {
      c.FillRound(box, 3, isHot ? p.accentHover : p.accent, opacity);
      TextStyle mark = icon;
      mark.size = 12;
      c.Text(L"\xE73E", box, mark, Rgba::Hex(0xFFFFFF), opacity);
    }
    else {
      c.FillRound(box, 3, isHot ? p.controlHover : p.surface, opacity);
      c.StrokeRound(box, 3, isHot ? p.accent : p.muted, 1, opacity);
    }
    TextStyle label;
    label.wrap = true;
    label.ellipsis = false;
    c.Text(w.text, { r.left + 22, r.top, r.right, r.bottom }, label, p.text, opacity);
    break;
  }
  case WidgetType::Region:
    break;
  }
}

} // namespace wplayer
