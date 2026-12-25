/************************************************************************
 *
 *  WPlayer - Drawing
 *
 *  FILE:      graphics.cpp
 *
 *  PURPOSE:   Direct2D render targets, cached DirectWrite text formats,
 *             the SVG path parser for the transport glyphs and tiled
 *             image upload. All factories are created on first use so a
 *             window that never paints costs nothing.
 *
 *  Update:    2026.11 Native Win32 port (2.0.0)
 *             2026.11 Repaint after a lost Direct2D device (lock, sleep)
 *
 ************************************************************************/

#include "graphics.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <map>
#include <mutex>
#include <tuple>

namespace wplayer {

namespace {

// Never released. In the Lister plugin their destructors would run while Total
// Commander's process shuts down, when the display driver's threads are gone,
// and crash inside the driver.
ComPtr<ID2D1Factory1>& factory = *new ComPtr<ID2D1Factory1>;
std::once_flag factoryOnce;
ComPtr<IDWriteFactory>& writer = *new ComPtr<IDWriteFactory>;

struct FormatKey {
  TextFont font;
  float size;
  bool semibold;
  bool bold;
  DWRITE_TEXT_ALIGNMENT align;
  bool wrap;
  bool ellipsis;
  bool center;
  bool operator<(const FormatKey& other) const
  {
    return std::tie(font, size, semibold, bold, align, wrap, ellipsis, center) <
      std::tie(other.font, other.size, other.semibold, other.bold, other.align, other.wrap, other.ellipsis, other.center);
  }
};

auto& formats = *new std::map<FormatKey, ComPtr<IDWriteTextFormat>>;

const wchar_t* FamilyName(TextFont font)
{
  switch (font) {
  case TextFont::Mono: return L"Consolas";
  case TextFont::Icon: return L"Segoe MDL2 Assets";
  default: return L"Segoe UI";
  }
}

// ===== SVG path data =====

class PathReader {
public:
  explicit PathReader(std::string_view data) : text(data) {}
  void SkipSeparators()
  {
    while (index < text.size() && (text[index] == ' ' || text[index] == ',')) index++;
  }
  bool AtEnd()
  {
    SkipSeparators();
    return index >= text.size();
  }
  bool NextIsCommand()
  {
    SkipSeparators();
    return index < text.size() && std::isalpha(static_cast<unsigned char>(text[index]));
  }
  char Command() { return text[index++]; }
  float Number()
  {
    SkipSeparators();
    const std::string token(text.substr(index, std::min<size_t>(32, text.size() - index)));
    char* end = nullptr;
    const float value = std::strtof(token.c_str(), &end);
    if (end == token.c_str()) throw AppError(L"Invalid path data.", AppError::Kind::InvalidData);
    index += static_cast<size_t>(end - token.c_str());
    return value;
  }
private:
  std::string_view text;
  size_t index = 0;
};

} // namespace

// ===== Factories =====

/*****************************************************************************
 * Gfx::Factory
 *
 * Multi-threaded because WarmUp creates the factory's first render target on
 * a worker thread while the UI thread may already be measuring text.
 *
 *****************************************************************************/
ID2D1Factory1* Gfx::Factory()
{
  std::call_once(factoryOnce, [] {
    const HRESULT hr = D2D1CreateFactory(D2D1_FACTORY_TYPE_MULTI_THREADED, __uuidof(ID2D1Factory1), nullptr,
      reinterpret_cast<void**>(factory.GetAddressOf()));
    if (FAILED(hr)) throw AppError(L"Direct2D is not available: " + SystemMessage(static_cast<DWORD>(hr)));
  });
  return factory.Get();
}

/*****************************************************************************
 * Gfx::WarmUp
 *
 * The factory's first render target creates its Direct3D device, which takes
 * ~100 ms (driver start-up); later targets share it and take ~1 ms. Creating
 * a throwaway target on a hidden window while the main window is still being
 * built moves that cost off the first paint. Failures are ignored: the first
 * paint then simply pays the cost itself.
 *
 *****************************************************************************/
void Gfx::WarmUp()
{
  const HWND window = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, L"STATIC", L"", WS_POPUP, 0, 0, 8, 8, nullptr,
    nullptr, nullptr, nullptr);
  if (!window) return;
  try {
    ComPtr<ID2D1HwndRenderTarget> target;
    const HRESULT hr = Factory()->CreateHwndRenderTarget(D2D1::RenderTargetProperties(),
      D2D1::HwndRenderTargetProperties(window, D2D1::SizeU(8, 8)), &target);
    if (SUCCEEDED(hr)) {
      target->BeginDraw();
      target->Clear(D2D1::ColorF(0, 0, 0, 1));
      target->EndDraw();
    }
  }
  catch (const AppError&) {
    // The UI thread reports a missing Direct2D when it first paints.
  }
  DestroyWindow(window);
}

IDWriteFactory* Gfx::Writer()
{
  if (!writer) {
    const HRESULT hr = DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
      reinterpret_cast<IUnknown**>(writer.GetAddressOf()));
    if (FAILED(hr)) throw AppError(L"DirectWrite is not available: " + SystemMessage(static_cast<DWORD>(hr)));
  }
  return writer.Get();
}

D2D1_COLOR_F Gfx::Color(const Rgba& color, float opacity)
{
  return { color.r, color.g, color.b, color.a * opacity };
}

/*****************************************************************************
 * Gfx::Format
 *
 * Formats are immutable once configured, so one per distinct style is
 * cached for the process lifetime.
 *
 *****************************************************************************/
IDWriteTextFormat* Gfx::Format(const TextStyle& style)
{
  const FormatKey key{ style.font, style.size, style.semibold, style.bold, style.align, style.wrap, style.ellipsis, style.centerVertically };
  auto found = formats.find(key);
  if (found != formats.end()) return found->second.Get();
  ComPtr<IDWriteTextFormat> format;
  const HRESULT hr = Writer()->CreateTextFormat(FamilyName(style.font), nullptr,
    style.bold ? DWRITE_FONT_WEIGHT_BOLD : style.semibold ? DWRITE_FONT_WEIGHT_SEMI_BOLD : DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STYLE_NORMAL,
    DWRITE_FONT_STRETCH_NORMAL, style.size, L"en-us", &format);
  if (FAILED(hr)) throw AppError(L"The UI font could not be created.");
  format->SetTextAlignment(style.align);
  format->SetParagraphAlignment(style.centerVertically ? DWRITE_PARAGRAPH_ALIGNMENT_CENTER : DWRITE_PARAGRAPH_ALIGNMENT_NEAR);
  format->SetWordWrapping(style.wrap ? DWRITE_WORD_WRAPPING_WRAP : DWRITE_WORD_WRAPPING_NO_WRAP);
  if (style.ellipsis) {
    ComPtr<IDWriteInlineObject> sign;
    Writer()->CreateEllipsisTrimmingSign(format.Get(), &sign);
    const DWRITE_TRIMMING trimming{ DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0 };
    format->SetTrimming(&trimming, sign.Get());
  }
  formats.emplace(key, format);
  return format.Get();
}

D2D1_SIZE_F Gfx::Measure(std::wstring_view text, const TextStyle& style, float maxWidth)
{
  TextStyle plain = style;
  plain.ellipsis = false;
  plain.align = DWRITE_TEXT_ALIGNMENT_LEADING;
  plain.centerVertically = false;
  ComPtr<IDWriteTextLayout> layout;
  const HRESULT hr = Writer()->CreateTextLayout(text.data(), static_cast<UINT32>(text.size()), Format(plain), maxWidth, 100000, &layout);
  if (FAILED(hr)) return { 0, 0 };
  DWRITE_TEXT_METRICS metrics{};
  layout->GetMetrics(&metrics);
  return { metrics.widthIncludingTrailingWhitespace, metrics.height };
}

float Gfx::LineHeight(const TextStyle& style)
{
  return Measure(L"Ag", style).height;
}

/*****************************************************************************
 * Gfx::Path
 *
 * Only the absolute commands the glyph table uses. A large-arc flag maps
 * to D2D1_ARC_SIZE_LARGE and sweep 1 to clockwise, as in SVG.
 *
 *****************************************************************************/
ComPtr<ID2D1PathGeometry> Gfx::Path(std::string_view data)
{
  ComPtr<ID2D1PathGeometry> geometry;
  Factory()->CreatePathGeometry(&geometry);
  ComPtr<ID2D1GeometrySink> sink;
  geometry->Open(&sink);
  sink->SetFillMode(D2D1_FILL_MODE_ALTERNATE);
  PathReader reader(data);
  D2D1_POINT_2F point{};
  bool open = false;
  char command = 'M';
  while (!reader.AtEnd()) {
    if (reader.NextIsCommand()) command = reader.Command();
    switch (command) {
    case 'M':
      if (open) sink->EndFigure(D2D1_FIGURE_END_OPEN);
      point.x = reader.Number();
      point.y = reader.Number();
      sink->BeginFigure(point, D2D1_FIGURE_BEGIN_FILLED);
      open = true;
      command = 'L';   // further pairs after M are lines, as in SVG
      break;
    case 'L':
      point.x = reader.Number();
      point.y = reader.Number();
      sink->AddLine(point);
      break;
    case 'H':
      point.x = reader.Number();
      sink->AddLine(point);
      break;
    case 'V':
      point.y = reader.Number();
      sink->AddLine(point);
      break;
    case 'A': {
      D2D1_ARC_SEGMENT arc{};
      arc.size.width = reader.Number();
      arc.size.height = reader.Number();
      arc.rotationAngle = reader.Number();
      arc.arcSize = reader.Number() != 0 ? D2D1_ARC_SIZE_LARGE : D2D1_ARC_SIZE_SMALL;
      arc.sweepDirection = reader.Number() != 0 ? D2D1_SWEEP_DIRECTION_CLOCKWISE : D2D1_SWEEP_DIRECTION_COUNTER_CLOCKWISE;
      point.x = reader.Number();
      point.y = reader.Number();
      arc.point = point;
      sink->AddArc(arc);
      break;
    }
    case 'Z':
      if (open) sink->EndFigure(D2D1_FIGURE_END_CLOSED);
      open = false;
      break;
    default:
      throw AppError(L"Unsupported path command.", AppError::Kind::InvalidData);
    }
  }
  if (open) sink->EndFigure(D2D1_FIGURE_END_OPEN);
  sink->Close();
  return geometry;
}

// ===== Canvas =====

bool Canvas::Begin()
{
  RECT client{};
  GetClientRect(hwnd, &client);
  const D2D1_SIZE_U size{ static_cast<UINT32>(std::max<LONG>(1, client.right)), static_cast<UINT32>(std::max<LONG>(1, client.bottom)) };
  if (!target) {
    const D2D1_RENDER_TARGET_PROPERTIES properties = D2D1::RenderTargetProperties();
    const HRESULT hr = Gfx::Factory()->CreateHwndRenderTarget(properties, D2D1::HwndRenderTargetProperties(hwnd, size), &target);
    if (FAILED(hr)) return false;
    target.As(&context);
    brush.Reset();
    generation++;
  }
  const UINT dpi = GetDpiForWindow(hwnd);
  scale = dpi / 96.0f;
  target->SetDpi(static_cast<float>(dpi), static_cast<float>(dpi));
  target->BeginDraw();
  target->SetTransform(D2D1::Matrix3x2F::Identity());
  return true;
}

bool Canvas::BeginPrint(HDC dc)
{
  RECT client{};
  GetClientRect(hwnd, &client);
  const D2D1_RENDER_TARGET_PROPERTIES properties = D2D1::RenderTargetProperties(D2D1_RENDER_TARGET_TYPE_SOFTWARE,
    D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_IGNORE));
  ComPtr<ID2D1DCRenderTarget> print;
  const HRESULT created = Gfx::Factory()->CreateDCRenderTarget(&properties, &print);
  if (FAILED(created)) return false;
  const HRESULT bound = print->BindDC(dc, &client);
  if (FAILED(bound)) return false;
  printTarget = print;
  printTarget.As(&context);
  // Device images and the brush belong to the window target's device.
  brush.Reset();
  generation++;
  const UINT dpi = GetDpiForWindow(hwnd);
  scale = dpi / 96.0f;
  printTarget->SetDpi(static_cast<float>(dpi), static_cast<float>(dpi));
  printTarget->BeginDraw();
  printTarget->SetTransform(D2D1::Matrix3x2F::Identity());
  return true;
}

void Canvas::End()
{
  if (printTarget) {
    printTarget->EndDraw();
    printTarget.Reset();
    brush.Reset();
    context.Reset();
    if (target) target.As(&context);
    generation++;
    return;
  }
  if (!target) return;
  const HRESULT hr = target->EndDraw();
  if (hr != D2DERR_RECREATE_TARGET) return;
  Release();
  // The frame was never presented (device lost on lock, sleep or a driver
  // reset); without another paint the window keeps stale garbage.
  InvalidateRect(hwnd, nullptr, FALSE);
}

void Canvas::Resize()
{
  if (!target) return;
  RECT client{};
  GetClientRect(hwnd, &client);
  target->Resize(D2D1::SizeU(static_cast<UINT32>(std::max<LONG>(1, client.right)), static_cast<UINT32>(std::max<LONG>(1, client.bottom))));
}

void Canvas::Release()
{
  brush.Reset();
  context.Reset();
  target.Reset();
}

float Canvas::Snap(float dip) const
{
  return std::round(dip * scale) / scale;
}

RectF Canvas::Snap(const RectF& rect) const
{
  return { Snap(rect.left), Snap(rect.top), Snap(rect.right), Snap(rect.bottom) };
}

ID2D1SolidColorBrush* Canvas::Brush(const Rgba& color, float opacity)
{
  if (!brush) context->CreateSolidColorBrush(Gfx::Color(color, opacity), &brush);
  else brush->SetColor(Gfx::Color(color, opacity));
  return brush.Get();
}

void Canvas::Clear(const Rgba& color)
{
  context->Clear(Gfx::Color(color));
}

void Canvas::Fill(const RectF& rect, const Rgba& color, float opacity)
{
  context->FillRectangle(rect.D2D(), Brush(color, opacity));
}

void Canvas::FillRound(const RectF& rect, float radius, const Rgba& color, float opacity)
{
  context->FillRoundedRectangle(D2D1::RoundedRect(rect.D2D(), radius, radius), Brush(color, opacity));
}

void Canvas::StrokeRound(const RectF& rect, float radius, const Rgba& color, float width, float opacity)
{
  // A stroke is centred on the outline; inset by half so it stays inside rect like a WPF Border.
  const RectF inner = rect.Inset(width / 2);
  context->DrawRoundedRectangle(D2D1::RoundedRect(inner.D2D(), radius, radius), Brush(color, opacity), width);
}

void Canvas::Border(const RectF& rect, float left, float top, float right, float bottom, const Rgba& color)
{
  const RectF r = Snap(rect);
  const float px = 1 / scale;
  auto side = [&](float value) { return value <= 0 ? 0.0f : std::max(px, Snap(value)); };
  const float l = side(left), t = side(top), rr = side(right), b = side(bottom);
  if (t > 0) Fill({ r.left, r.top, r.right, r.top + t }, color);
  if (b > 0) Fill({ r.left, r.bottom - b, r.right, r.bottom }, color);
  if (l > 0) Fill({ r.left, r.top + t, r.left + l, r.bottom - b }, color);
  if (rr > 0) Fill({ r.right - rr, r.top + t, r.right, r.bottom - b }, color);
}

void Canvas::Line(float x1, float y1, float x2, float y2, const Rgba& color, float width, float opacity)
{
  context->DrawLine({ x1, y1 }, { x2, y2 }, Brush(color, opacity), width);
}

void Canvas::FillEllipse(float cx, float cy, float radius, const Rgba& color, float opacity)
{
  context->FillEllipse(D2D1::Ellipse({ cx, cy }, radius, radius), Brush(color, opacity));
}

void Canvas::StrokeEllipse(float cx, float cy, float radius, const Rgba& color, float width, float opacity)
{
  context->DrawEllipse(D2D1::Ellipse({ cx, cy }, radius, radius), Brush(color, opacity), width);
}

void Canvas::Text(std::wstring_view text, const RectF& rect, const TextStyle& style, const Rgba& color, float opacity)
{
  if (text.empty() || rect.Width() <= 0) return;
  context->DrawText(text.data(), static_cast<UINT32>(text.size()), Gfx::Format(style), rect.D2D(), Brush(color, opacity),
    D2D1_DRAW_TEXT_OPTIONS_CLIP);
}

void Canvas::Shape(ID2D1Geometry* geometry, const RectF& rect, const Rgba& color, float opacity)
{
  D2D1_MATRIX_3X2_F previous{};
  context->GetTransform(&previous);
  const D2D1_MATRIX_3X2_F transform = D2D1::Matrix3x2F::Scale(rect.Width() / 24, rect.Height() / 24) *
    D2D1::Matrix3x2F::Translation(rect.left, rect.top) * previous;
  context->SetTransform(transform);
  context->FillGeometry(geometry, Brush(color, opacity));
  context->SetTransform(previous);
}

void Canvas::StrokeShape(ID2D1Geometry* geometry, const D2D1_MATRIX_3X2_F& transform, const Rgba& color, float width, float opacity)
{
  D2D1_MATRIX_3X2_F previous{};
  context->GetTransform(&previous);
  context->SetTransform(transform * previous);
  context->DrawGeometry(geometry, Brush(color, opacity), width);
  context->SetTransform(previous);
}

void Canvas::PushClip(const RectF& rect)
{
  context->PushAxisAlignedClip(rect.D2D(), D2D1_ANTIALIAS_MODE_ALIASED);
}

void Canvas::PopClip()
{
  context->PopAxisAlignedClip();
}

/*****************************************************************************
 * Canvas::Upload
 *
 * Splits the frame into tiles no larger than the device allows. Most
 * frames are a single tile because fit mode decodes at viewport size.
 *
 *****************************************************************************/
std::shared_ptr<DeviceImage> Canvas::Upload(const ImageFrame& frame)
{
  auto image = std::make_shared<DeviceImage>();
  image->width = frame.pixelWidth;
  image->height = frame.pixelHeight;
  image->generation = generation;
  if (!context) return image;
  const int limit = static_cast<int>(std::max<UINT32>(1024, context->GetMaximumBitmapSize()));
  const D2D1_BITMAP_PROPERTIES properties = D2D1::BitmapProperties(
    D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED), 96, 96);
  const size_t stride = static_cast<size_t>(frame.pixelWidth) * 4;
  for (int y = 0; y < frame.pixelHeight; y += limit) {
    for (int x = 0; x < frame.pixelWidth; x += limit) {
      DeviceImage::Tile tile{ nullptr, x, y, std::min(limit, frame.pixelWidth - x), std::min(limit, frame.pixelHeight - y) };
      const uint8_t* source = frame.bgra.data() + static_cast<size_t>(y) * stride + static_cast<size_t>(x) * 4;
      const HRESULT hr = context->CreateBitmap(D2D1::SizeU(static_cast<UINT32>(tile.width), static_cast<UINT32>(tile.height)),
        source, static_cast<UINT32>(stride), properties, &tile.bitmap);
      if (FAILED(hr)) throw AppError(L"The image could not be uploaded to the display: " + SystemMessage(static_cast<DWORD>(hr)));
      image->tiles.push_back(std::move(tile));
    }
  }
  return image;
}

void Canvas::DrawImage(const DeviceImage& image, const RectF& dest, bool highQuality)
{
  if (image.width <= 0 || image.height <= 0) return;
  const float sx = dest.Width() / image.width;
  const float sy = dest.Height() / image.height;
  const D2D1_INTERPOLATION_MODE mode = highQuality ? D2D1_INTERPOLATION_MODE_HIGH_QUALITY_CUBIC : D2D1_INTERPOLATION_MODE_NEAREST_NEIGHBOR;
  for (const auto& tile : image.tiles) {
    const D2D1_RECT_F rect{ dest.left + tile.x * sx, dest.top + tile.y * sy,
      dest.left + (tile.x + tile.width) * sx, dest.top + (tile.y + tile.height) * sy };
    context->DrawBitmap(tile.bitmap.Get(), &rect, 1.0f, mode, nullptr, nullptr);
  }
}

void Canvas::Shadow(const RectF& rect, float radius, float opacity)
{
  const Rgba black{ 0, 0, 0, 1 };
  for (int i = 3; i >= 1; i--) {
    const float spread = i * 0.5f;
    const RectF r{ rect.left - spread, rect.top - spread + 1, rect.right + spread, rect.bottom + spread + 1 };
    FillRound(r, radius + spread, black, opacity / 3);
  }
}

} // namespace wplayer
