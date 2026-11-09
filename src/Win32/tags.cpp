/************************************************************************
 *
 *  WPlayer - TagLib Access
 *
 *  FILE:      tags.cpp
 *
 *  PURPOSE:   See tags.h. TagLib reports failures by returning a null
 *             file rather than throwing; that is translated into the
 *             AppError the callers already handle.
 *
 *  Update:    2026.11 Native Win32 port (2.0.0)
 *
 ************************************************************************/

#include "tags.h"
#include "util.h"

#include <taglib/fileref.h>
#include <taglib/tfilestream.h>
#include <taglib/tpropertymap.h>
#include <taglib/tvariant.h>

namespace wplayer::Tags {

/*
 * FileRef(path) opens with write access, so the shell's lyrics read of the
 * same file failed with a sharing violation while artwork was loading. A
 * read-only stream holds no write access and does not block it. FileRef
 * does not own the stream, so the stream is declared first and outlives it.
 */
struct ReadOnlyTags {
  explicit ReadOnlyTags(const std::wstring& path) : stream(path.c_str(), true), file(&stream, false)
  {
    if (!stream.isOpen() || file.isNull()) {
      throw AppError(L"The file's tags could not be read: " + FileName(path), AppError::Kind::InvalidData);
    }
  }
  TagLib::FileStream stream;
  TagLib::FileRef file;
};

BasicTags Read(const std::wstring& path)
{
  const ReadOnlyTags opened(path);
  const TagLib::FileRef& file = opened.file;
  BasicTags tags;
  const TagLib::PropertyMap properties = file.properties();
  const auto title = properties.find("TITLE");
  if (title != properties.end() && !title->second.isEmpty()) tags.title = title->second.front().toWString();
  const auto artist = properties.find("ARTIST");
  if (artist != properties.end()) {
    for (const auto& value : artist->second) tags.performers.push_back(value.toWString());
  }
  const auto album = properties.find("ALBUM");
  if (album != properties.end() && !album->second.isEmpty()) tags.album = album->second.front().toWString();
  return tags;
}

std::vector<Picture> ReadPictures(const std::wstring& path)
{
  const ReadOnlyTags opened(path);
  const TagLib::FileRef& file = opened.file;
  std::vector<Picture> pictures;
  for (const auto& entry : file.complexProperties("PICTURE")) {
    Picture picture;
    const TagLib::ByteVector data = entry.value("data").toByteVector();
    picture.data.assign(data.data(), data.size());
    picture.mimeType = entry.value("mimeType").toString().toWString();
    picture.type = entry.value("pictureType").toString().toWString();
    pictures.push_back(std::move(picture));
  }
  return pictures;
}

} // namespace wplayer::Tags
