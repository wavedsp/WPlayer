/************************************************************************
 *
 *  WPlayer - Cover art
 *
 *  FILE:      artwork.cpp
 *
 *  PURPOSE:   Reads the front cover (or the first picture) with TagLib and
 *             decodes it with WIC at no more than 512 pixels wide; files
 *             without embedded art fall back to the shell thumbnail, but
 *             never to a file-type icon.
 *
 *  Update:    2026.11 Native Win32 port (2.0.0)
 *
 ************************************************************************/

#include "artwork.h"

#include "models.h"
#include "tags.h"

#include <shobjidl.h>
#include <wincodec.h>
#include <wrl/client.h>

#include <algorithm>
#include <exception>
#include <mutex>
#include <thread>

namespace wplayer::Artwork {

using Microsoft::WRL::ComPtr;

namespace {

std::mutex gate;

void Check(HRESULT hr, const wchar_t* what)
{
  if (FAILED(hr)) throw AppError(std::wstring(what) + L": " + Trim(SystemMessage(static_cast<DWORD>(hr))), AppError::Kind::InvalidData);
}

ComPtr<IWICImagingFactory> Factory()
{
  ComPtr<IWICImagingFactory> factory;
  Check(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory)), L"WIC is unavailable");
  return factory;
}

ImageFrame CopyPixels(IWICImagingFactory* factory, IWICBitmapSource* source)
{
  ComPtr<IWICFormatConverter> converter;
  Check(factory->CreateFormatConverter(&converter), L"The picture could not be converted");
  Check(converter->Initialize(source, GUID_WICPixelFormat32bppPBGRA, WICBitmapDitherTypeNone, nullptr, 0, WICBitmapPaletteTypeCustom),
    L"The picture could not be converted");
  UINT width = 0, height = 0;
  Check(converter->GetSize(&width, &height), L"The picture could not be read");
  ImageFrame frame;
  frame.pixelWidth = static_cast<int>(width);
  frame.pixelHeight = static_cast<int>(height);
  frame.bgra.resize(static_cast<size_t>(width) * height * 4);
  Check(converter->CopyPixels(nullptr, width * 4, static_cast<UINT>(frame.bgra.size()), frame.bgra.data()), L"The picture could not be read");
  return frame;
}

/*****************************************************************************
 * Thumbnail
 *
 * SIIGBF_THUMBNAILONLY fails for files without a cover; that is "no art",
 * not an error. Some extractors leave the alpha channel at zero, which
 * would draw nothing, so such bitmaps are made opaque.
 *
 *****************************************************************************/
std::shared_ptr<const ImageFrame> Thumbnail(const std::wstring& path)
{
  ComPtr<IShellItemImageFactory> item;
  const HRESULT created = SHCreateItemFromParsingName(path.c_str(), nullptr, IID_PPV_ARGS(&item));
  Check(created, L"Artwork could not be read");
  HBITMAP bitmap = nullptr;
  const HRESULT result = item->GetImage({ 512, 512 }, SIIGBF_THUMBNAILONLY | SIIGBF_BIGGERSIZEOK, &bitmap);
  if (result == E_FAIL || result == static_cast<HRESULT>(0x8004B200)) return nullptr;
  Check(result, L"Artwork could not be read");
  struct Deleter {
    HBITMAP handle;
    ~Deleter() { DeleteObject(handle); }
  } owner{ bitmap };
  const ComPtr<IWICImagingFactory> factory = Factory();
  ComPtr<IWICBitmap> wic;
  Check(factory->CreateBitmapFromHBITMAP(bitmap, nullptr, WICBitmapUseAlpha, &wic), L"Artwork could not be read");
  ImageFrame frame = CopyPixels(factory.Get(), wic.Get());
  bool transparent = true;
  for (size_t i = 3; i < frame.bgra.size() && transparent; i += 4) transparent = frame.bgra[i] == 0;
  if (transparent) {
    ComPtr<IWICBitmap> opaque;
    Check(factory->CreateBitmapFromHBITMAP(bitmap, nullptr, WICBitmapIgnoreAlpha, &opaque), L"Artwork could not be read");
    frame = CopyPixels(factory.Get(), opaque.Get());
  }
  return std::make_shared<const ImageFrame>(std::move(frame));
}

std::shared_ptr<const ImageFrame> Read(const std::wstring& path)
{
  const std::vector<Tags::Picture> pictures = Tags::ReadPictures(path);
  const auto front = std::find_if(pictures.begin(), pictures.end(), [](const Tags::Picture& p) { return p.type == L"Front Cover"; });
  const Tags::Picture* picture = front != pictures.end() ? &*front : pictures.empty() ? nullptr : &pictures.front();
  if (picture) return std::make_shared<const ImageFrame>(Decode(picture->data));
  return Thumbnail(path);
}

} // namespace

ImageFrame Decode(const std::string& bytes)
{
  if (bytes.size() > MaximumBytes) throw AppError(L"Embedded artwork exceeds the 8 MiB limit.", AppError::Kind::InvalidData);
  const ComPtr<IWICImagingFactory> factory = Factory();
  ComPtr<IWICStream> stream;
  Check(factory->CreateStream(&stream), L"The picture could not be read");
  Check(stream->InitializeFromMemory(reinterpret_cast<BYTE*>(const_cast<char*>(bytes.data())), static_cast<DWORD>(bytes.size())),
    L"The picture could not be read");
  ComPtr<IWICBitmapDecoder> decoder;
  Check(factory->CreateDecoderFromStream(stream.Get(), nullptr, WICDecodeMetadataCacheOnDemand, &decoder),
    L"No imaging component suitable to complete this operation was found");
  ComPtr<IWICBitmapFrameDecode> source;
  Check(decoder->GetFrame(0, &source), L"The picture could not be read");
  UINT width = 0, height = 0;
  Check(source->GetSize(&width, &height), L"The picture could not be read");
  if (width > MaximumDimension || height > MaximumDimension) {
    throw AppError(L"Embedded artwork exceeds the 4096-pixel dimension limit.", AppError::Kind::InvalidData);
  }
  if (width == 0 || height == 0) throw AppError(L"The embedded picture is empty.", AppError::Kind::InvalidData);
  if (width <= DecodeWidth) return CopyPixels(factory.Get(), source.Get());
  const UINT scaledHeight = std::max(1u, static_cast<UINT>((static_cast<unsigned long long>(height) * DecodeWidth + width / 2) / width));
  ComPtr<IWICBitmapScaler> scaler;
  Check(factory->CreateBitmapScaler(&scaler), L"The picture could not be scaled");
  Check(scaler->Initialize(source.Get(), DecodeWidth, scaledHeight, WICBitmapInterpolationModeFant), L"The picture could not be scaled");
  return CopyPixels(factory.Get(), scaler.Get());
}

/*****************************************************************************
 * Load
 *
 * Runs on its own STA thread as 1.x did: some thumbnail extractors are
 * apartment-threaded and misbehave on the MTA background workers.
 *
 *****************************************************************************/
ArtworkResult Load(const std::wstring& path, const CancelToken& cancel)
{
  if (AudioFiles::IsRaw(path)) return {};
  std::lock_guard<std::mutex> lock(gate);
  ThrowIfCancelled(cancel);
  ArtworkResult result;
  std::exception_ptr failure;
  std::thread worker([&] {
    const HRESULT com = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    try {
      result.image = Read(path);
    }
    catch (const AppError& error) {
      result.warning = L"Artwork could not be read: " + error.Message();
    }
    catch (...) {
      failure = std::current_exception();
    }
    if (SUCCEEDED(com)) CoUninitialize();
  });
  worker.join();
  if (failure) std::rethrow_exception(failure);
  ThrowIfCancelled(cancel);
  return result;
}

} // namespace wplayer::Artwork
