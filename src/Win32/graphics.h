/************************************************************************
 *
 *  WPlayer - Drawing
 *
 *  FILE:      graphics.h
 *
 *  PURPOSE:   A thin Direct2D/DirectWrite layer shared by every painted
 *             window. Coordinates are DIPs (the render target carries the
 *             window DPI), so layout numbers match 1.x's XAML directly;
 *             Snap() rounds edges to device pixels the way WPF's
 *             UseLayoutRounding does, which keeps 1-DIP borders crisp at
 *             fractional scales.
 *
 *  Update:    2026.11 Native Win32 port (2.0.0)
 *
 ************************************************************************/

#pragma once

#include "theme.h"

#include <d2d1_1.h>
#include <dwrite.h>
#include <wrl/client.h>

#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace wplayer {

// Premultiplied 32-bit BGRA, rows packed (stride = pixelWidth * 4).
struct ImageFrame {
  int pixelWidth = 0;
  int pixelHeight = 0;
  std::vector<uint8_t> bgra;
};

using Microsoft::WRL::ComPtr;

struct RectF {
  float left = 0, top = 0, right = 0, bottom = 0;
  float Width() const { return right - left; }
  float Height() const { return bottom - top; }
  bool Contains(float x, float y) const { return x >= left && x < right && y >= top && y < bottom; }
  RectF Inset(float l, float t, float r, float b) const { return { left + l, top + t, right - r, bottom - b }; }
  RectF Inset(float all) const { return Inset(all, all, all, all); }
  D2D1_RECT_F D2D() const { return { left, top, right, bottom }; }
};

enum class TextFont { Ui, Mono, Icon };

struct TextStyle {
  TextFont font = TextFont::Ui;
  float size = 13;
  bool semibold = false;
  bool bold = false;
  DWRITE_TEXT_ALIGNMENT align = DWRITE_TEXT_ALIGNMENT_LEADING;
  bool wrap = false;
  bool ellipsis = true;
  bool centerVertically = true;
};

namespace Gfx {
ID2D1Factory1* Factory();
// Run once on a worker thread at startup.
void WarmUp();
IDWriteFactory* Writer();
D2D1_COLOR_F Color(const Rgba& color, float opacity = 1);
IDWriteTextFormat* Format(const TextStyle& style);
// The 24x24 transport shapes are written as SVG path data (M L H V A Z, absolute).
ComPtr<ID2D1PathGeometry> Path(std::string_view data);
// Natural size of text laid out with no width limit (wrap: within maxWidth).
D2D1_SIZE_F Measure(std::wstring_view text, const TextStyle& style, float maxWidth = 100000);
// One DIP of the Segoe UI 13 line height, used by layout code.
float LineHeight(const TextStyle& style);
}

// A decoded picture uploaded to the GPU; tiled because Direct2D bitmaps
// have a maximum edge (16384 px on most hardware) and actual-size mode
// shows full-resolution images.
struct DeviceImage {
  struct Tile {
    ComPtr<ID2D1Bitmap> bitmap;
    int x, y, width, height;
  };
  std::vector<Tile> tiles;
  int width = 0;
  int height = 0;
  int generation = 0;   // Canvas::Generation() it was uploaded to
};

class Canvas {
public:
  explicit Canvas(HWND window) : hwnd(window) {}
  // False when the target cannot be created (no drawing this frame).
  bool Begin();
  // Draws one frame into dc (WM_PRINTCLIENT); End() returns to the window target.
  bool BeginPrint(HDC dc);
  void End();
  void Resize();
  void Release();
  float Scale() const { return scale; }
  // Changes whenever the device target is recreated and uploads must be redone.
  int Generation() const { return generation; }
  float Snap(float dip) const;
  RectF Snap(const RectF& rect) const;
  ID2D1DeviceContext* Context() const { return context.Get(); }

  void Clear(const Rgba& color);
  void Fill(const RectF& rect, const Rgba& color, float opacity = 1);
  void FillRound(const RectF& rect, float radius, const Rgba& color, float opacity = 1);
  void StrokeRound(const RectF& rect, float radius, const Rgba& color, float width = 1, float opacity = 1);
  // A border drawn inside rect with each side snapped to whole device pixels.
  void Border(const RectF& rect, float left, float top, float right, float bottom, const Rgba& color);
  void Line(float x1, float y1, float x2, float y2, const Rgba& color, float width = 1, float opacity = 1);
  void FillEllipse(float cx, float cy, float radius, const Rgba& color, float opacity = 1);
  void StrokeEllipse(float cx, float cy, float radius, const Rgba& color, float width = 1, float opacity = 1);
  void Text(std::wstring_view text, const RectF& rect, const TextStyle& style, const Rgba& color, float opacity = 1);
  // Maps a 24x24 path box onto rect.
  void Shape(ID2D1Geometry* geometry, const RectF& rect, const Rgba& color, float opacity = 1);
  void StrokeShape(ID2D1Geometry* geometry, const D2D1_MATRIX_3X2_F& transform, const Rgba& color, float width, float opacity = 1);
  void PushClip(const RectF& rect);
  void PopClip();
  std::shared_ptr<DeviceImage> Upload(const ImageFrame& frame);
  // Draws image scaled into dest (DIPs); source pixels outside clip are skipped by Direct2D.
  void DrawImage(const DeviceImage& image, const RectF& dest, bool highQuality);
  // A soft shadow beneath a rounded rectangle, as 1.x's DropShadowEffect(BlurRadius 3, depth 1).
  void Shadow(const RectF& rect, float radius, float opacity);

private:
  ID2D1SolidColorBrush* Brush(const Rgba& color, float opacity);
  HWND hwnd;
  ComPtr<ID2D1HwndRenderTarget> target;
  ComPtr<ID2D1DeviceContext> context;
  ComPtr<ID2D1DCRenderTarget> printTarget;
  ComPtr<ID2D1SolidColorBrush> brush;
  float scale = 1;
  int generation = 0;
};

} // namespace wplayer
