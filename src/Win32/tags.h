/************************************************************************
 *
 *  WPlayer - TagLib Access
 *
 *  FILE:      tags.h
 *
 *  PURPOSE:   The small read-side surface of TagLib (tag.dll) that the
 *             importer and the artwork loader need, kept behind plain
 *             C++ types so TagLib's headers are only seen by tags.cpp and
 *             editor.cpp.
 *
 *  Update:    2026.11 Native Win32 port (2.0.0)
 *
 ************************************************************************/

#pragma once

#include <optional>
#include <string>
#include <vector>

namespace wplayer::Tags {

struct BasicTags {
  std::wstring title;            // empty when the tag has none
  std::vector<std::wstring> performers;
  std::wstring album;
};

// Throws AppError when the file cannot be parsed.
BasicTags Read(const std::wstring& path);

struct Picture {
  std::string data;
  std::wstring mimeType;
  std::wstring type;             // TagLib's picture type name, e.g. "Front Cover"
};

// Every embedded picture in tag order; empty for formats without pictures.
std::vector<Picture> ReadPictures(const std::wstring& path);

} // namespace wplayer::Tags
