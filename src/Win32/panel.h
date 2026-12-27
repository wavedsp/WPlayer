/************************************************************************
 *
 *  WPlayer - Painted panels
 *
 *  FILE:      panel.h
 *
 *  PURPOSE:   The base for every custom-drawn child window and the small
 *             widget model they share: buttons in the five 1.x styles,
 *             sliders, the combo box face, the Fluent expander header and
 *             tooltip-only regions. A panel owns its widgets for its whole
 *             life, so callbacks may safely refer to them; layout only
 *             moves them or hides them.
 *
 *  Update:    2026.11 Native Win32 port (2.0.0)
 *
 ************************************************************************/

#pragma once

#include "graphics.h"

#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace wplayer {

enum class WidgetType {
  Button,      // App.xaml Button: Surface face, PanelBorder outline, radius 3
  Icon,        // IconButton: transparent, Segoe MDL2 glyph at 16
  Transport,   // TransportButton: AccentText solid shapes, Selection when pressed
  Kind,        // the Images / Videos segments
  Tab,         // folder tabs with the accent top bar
  Slider,
  Combo,
  Expander,
  Check,       // CheckBox: box and label; active is IsChecked
  Region       // not drawn; carries a tooltip
};

enum class Tone { Normal, Muted, Accent };

struct Widget {
  WidgetType type = WidgetType::Button;
  RectF rect;                  // DIPs, excluding the XAML margin
  bool visible = true;
  bool enabled = true;
  bool active = false;         // Kind/Tab selected, Expander expanded
  Tone tone = Tone::Normal;
  std::wstring text;
  wchar_t glyph = 0;
  ComPtr<ID2D1PathGeometry> shape;
  std::wstring tooltip;
  std::function<void()> onClick;
  // Sliders
  double minimum = 0, maximum = 1, value = 0;
  bool dragging = false;
  float dragOffset = 0;
  bool snapToInteger = false;
  std::function<void(double)> onChange;   // every value change made by the user
  std::function<void()> onRelease;        // drag finished (also on lost capture)
  std::function<void(int)> onWheel;       // +1 / -1 per notch
};

// Natural sizes of the 1.x styles, in DIPs.
namespace Metrics {
constexpr float Font = 13;
constexpr float CompactButton = 30;   // CompactTransportButton without its 1 DIP margin
constexpr float IconButtonWidth = 34;
constexpr float ButtonHeight = 30;
}

class Panel {
public:
  Panel() = default;
  virtual ~Panel();
  Panel(const Panel&) = delete;
  Panel& operator=(const Panel&) = delete;
  HWND Create(HWND parent, DWORD style = WS_CHILD | WS_VISIBLE | WS_CLIPCHILDREN | WS_CLIPSIBLINGS, DWORD exStyle = 0);
  HWND Handle() const { return hwnd; }
  void Invalidate() const;
  float Scale() const;
  // Places the window; rect is in parent client pixels.
  void Place(int x, int y, int width, int height) const;
  float Width() const { return width; }
  float Height() const { return height; }
  // Re-applies palette-dependent window state (scrollbar theme, tooltip theme).
  virtual void ThemeChanged();

protected:
  virtual void OnPaint(Canvas& canvas) = 0;
  virtual void OnLayout() {}
  // Return true when handled; result is then the window procedure's return value.
  virtual bool OnMessage(UINT message, WPARAM wParam, LPARAM lParam, LRESULT& result);
  // A finger moved a list that shows its scrollbar, by `distance` DIPs (down is
  // positive); `end` once it, and the glide after it, has stopped.
  virtual void OnFinger(float distance, bool end);
  Widget& Add(WidgetType type);
  Widget* HitTest(float x, float y) const;
  void DrawWidget(Canvas& canvas, const Widget& widget) const;
  void DrawWidgets(Canvas& canvas) const;
  // Reapplies the tooltip after a widget's text changed under the mouse.
  void RefreshTooltip();
  float ToDip(int pixels) const { return pixels / Scale(); }
  const Widget* Hot() const { return hot; }
  const Widget* Pressed() const { return pressed; }

  HWND hwnd = nullptr;
  Canvas canvas{ nullptr };
  std::vector<std::unique_ptr<Widget>> widgets;
  float width = 0;
  float height = 0;

private:
  static LRESULT CALLBACK Procedure(HWND window, UINT message, WPARAM wParam, LPARAM lParam);
  LRESULT Dispatch(UINT message, WPARAM wParam, LPARAM lParam);
  bool Gesture(UINT message, LPARAM lParam);
  void SetHot(Widget* widget);
  void SlideTo(Widget& slider, float x);
  void EndSlide();
  void UpdateTooltip();
  Widget* hot = nullptr;
  Widget* pressed = nullptr;
  HWND tooltip = nullptr;
  bool tracking = false;
  LONG fingerY = 0;
};

// Value for a slider thumb x position (DIPs), and the reverse.
double SliderValueAt(const Widget& slider, float x);
float SliderThumbX(const Widget& slider);

} // namespace wplayer
