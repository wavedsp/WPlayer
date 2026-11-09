/************************************************************************
 *
 *  WPlayer - Cover art
 *
 *  FILE:      artwork.h
 *
 *  PURPOSE:   Embedded cover art through TagLib, decoded by WIC, with the
 *             Windows thumbnail cache as the fallback (1.x Artwork.cs).
 *
 *  Update:    2026.11 Native Win32 port (2.0.0)
 *
 ************************************************************************/

#pragma once

#include "graphics.h"
#include "util.h"

#include <memory>
#include <string>

namespace wplayer {

struct ArtworkResult {
  std::shared_ptr<const ImageFrame> image;   // null when the file has no cover
  std::wstring warning;
};

namespace Artwork {
inline constexpr size_t MaximumBytes = 8 * 1024 * 1024;
inline constexpr unsigned MaximumDimension = 4096;
inline constexpr unsigned DecodeWidth = 512;
// Worker-thread load; one at a time. Errors become the warning; cancellation throws Cancelled.
ArtworkResult Load(const std::wstring& path, const CancelToken& cancel);
// Decodes picture bytes to premultiplied BGRA no wider than DecodeWidth. Throws AppError(InvalidData).
ImageFrame Decode(const std::string& bytes);
} // namespace Artwork

} // namespace wplayer
