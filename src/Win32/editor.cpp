/************************************************************************
 *
 *  WPlayer - Audio file property editing
 *
 *  FILE:      editor.cpp
 *
 *  PURPOSE:   TagLib-based staging of Title/Artist/Album and front-cover
 *             edits on a temporary copy, with ReplaceFile commits that keep
 *             recovery backups, rename-without-overwrite and .lrc sidecar
 *             handling, and the rollback and cleanup reporting of 1.x.
 *
 *  Update:    2026.11 Native Win32 port (2.0.0)
 *
 ************************************************************************/

#include "editor.h"

#include "lyrics.h"
#include "models.h"

#include <taglib/asffile.h>
#include <taglib/fileref.h>
#include <taglib/id3v2header.h>
#include <taglib/id3v2tag.h>
#include <taglib/mpegfile.h>
#include <taglib/tpropertymap.h>
#include <taglib/tvariant.h>
#include <taglib/wavfile.h>

#include <wincodec.h>
#include <wrl/client.h>

#include <algorithm>

namespace wplayer {

namespace {

using Microsoft::WRL::ComPtr;

// ===================== File system steps =======================

struct Stamp {
  bool exists = false;
  long long size = 0;
  FILETIME written{};
};

Stamp ReadStamp(const std::wstring& path)
{
  WIN32_FILE_ATTRIBUTE_DATA data{};
  const BOOL found = GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &data);
  if (!found || (data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) return {};
  Stamp stamp;
  stamp.exists = true;
  stamp.size = (static_cast<long long>(data.nFileSizeHigh) << 32) | data.nFileSizeLow;
  stamp.written = data.ftLastWriteTime;
  return stamp;
}

bool SameStamp(const Stamp& a, const Stamp& b)
{
  return a.exists == b.exists && a.size == b.size && CompareFileTime(&a.written, &b.written) == 0;
}

bool PathExists(const std::wstring& path)
{
  return GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES;
}

// File.Replace: the original keeps its identity (ACLs, creation time) and moves to backup.
void ReplaceWith(const std::wstring& replacement, const std::wstring& target, const std::wstring* backup)
{
  const BOOL replaced = ReplaceFileW(target.c_str(), replacement.c_str(), backup ? backup->c_str() : nullptr,
    REPLACEFILE_IGNORE_MERGE_ERRORS, nullptr, nullptr);
  if (!replaced) ThrowFileError(GetLastError(), target);
}

void MoveWithoutOverwrite(const std::wstring& from, const std::wstring& to)
{
  const BOOL moved = MoveFileExW(from.c_str(), to.c_str(), MOVEFILE_COPY_ALLOWED);
  if (!moved) ThrowFileError(GetLastError(), from);
}

void CopyNew(const std::wstring& from, const std::wstring& to)
{
  const BOOL copied = CopyFileW(from.c_str(), to.c_str(), TRUE);
  if (!copied) ThrowFileError(GetLastError(), from);
}

void DeleteIfPresent(const std::wstring& path)
{
  const BOOL deleted = DeleteFileW(path.c_str());
  if (deleted) return;
  const DWORD error = GetLastError();
  if (error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND) return;
  ThrowFileError(error, path);
}

std::wstring Unique(const std::wstring& prefix, const std::wstring& suffix)
{
  return prefix + L".wplayer-" + GuidCompact(NewGuid()) + suffix;
}

// ===================== Validation =======================

bool IsNumberedDevice(const std::wstring& stem, const wchar_t* prefix)
{
  return stem.size() == 4 && EqualsIgnoreCase(stem.substr(0, 3), prefix) && stem[3] >= L'1' && stem[3] <= L'9';
}

bool IsValidFileName(const std::wstring& name)
{
  if (Trim(name).empty() || name != Trim(name) || name.back() == L'.') return false;
  for (const wchar_t c : name) {
    if (c < 32 || wcschr(L"\"<>|:*?\\/", c)) return false;
  }
  const std::wstring stem = ToUpperInvariant(name.substr(0, name.find(L'.')));
  if (stem == L"CON" || stem == L"PRN" || stem == L"AUX" || stem == L"NUL") return false;
  return !IsNumberedDevice(stem, L"COM") && !IsNumberedDevice(stem, L"LPT");
}

void CheckWic(HRESULT hr)
{
  if (FAILED(hr)) throw AppError(L"Artwork must be a single JPEG or PNG image, at most 4096 by 4096 pixels.", AppError::Kind::InvalidData);
}

// ===================== Tags =======================

TagLib::String TagText(const std::wstring& text)
{
  return TagLib::String(text);
}

std::wstring Joined(const TagLib::PropertyMap& properties, const char* key)
{
  const auto found = properties.find(key);
  if (found == properties.end()) return L"";
  std::wstring text;
  for (const TagLib::String& value : found->second) {
    if (!text.empty()) text += L"; ";
    text += value.toWString();
  }
  return text;
}

TagLib::ID3v2::Version KeptVersion(TagLib::ID3v2::Tag* tag, bool present)
{
  // TagLib cannot write ID3v2.2, and TagLibSharp created new tags as 2.3.
  const bool v4 = present && tag && tag->header()->majorVersion() == 4;
  return v4 ? TagLib::ID3v2::v4 : TagLib::ID3v2::v3;
}

std::string PictureMime(const std::string& bytes)
{
  return bytes.size() >= 4 && static_cast<unsigned char>(bytes[0]) == 0x89 && bytes.compare(1, 3, "PNG") == 0 ? "image/png" : "image/jpeg";
}

/*****************************************************************************
 * WriteTags
 *
 * Each format is saved with the tag types it already had on disk (plus the
 * ID3v2 tag that MP3 and WAV edits live in), so an edit neither strips nor
 * adds unrelated tag blocks. RIFF INFO receives IART/IPRD through TagLib's
 * Info tag, which is what Windows reads for WAV.
 *
 *****************************************************************************/
void WriteTags(const std::wstring& path, const MetadataEdit& edit)
{
  TagLib::FileRef ref(path.c_str(), false);
  if (ref.isNull() || !ref.tag()) throw AppError(L"The file's tags could not be read: " + path, AppError::Kind::InvalidData);
  TagLib::File* file = ref.file();
  TagLib::Tag* tag = ref.tag();
  if (edit.title) tag->setTitle(TagText(*edit.title));
  if (edit.artist) tag->setArtist(TagText(*edit.artist));
  if (edit.album) tag->setAlbum(TagText(*edit.album));
  if (edit.artwork) {
    const TagLib::List<TagLib::VariantMap> pictures = file->complexProperties("PICTURE");
    if (!edit.replaceArtwork && !pictures.isEmpty()) {
      throw AppError(L"Artwork already exists. Select explicit replacement to overwrite it.");
    }
    TagLib::VariantMap front;
    front["data"] = TagLib::ByteVector(edit.artwork->data(), static_cast<unsigned>(edit.artwork->size()));
    front["mimeType"] = TagLib::String(PictureMime(*edit.artwork));
    front["pictureType"] = TagLib::String("Front Cover");
    front["description"] = TagLib::String();
    TagLib::List<TagLib::VariantMap> updated;
    updated.append(front);
    for (const TagLib::VariantMap& picture : pictures) {
      if (picture.value("pictureType").toString() != "Front Cover") updated.append(picture);
    }
    const bool stored = file->setComplexProperties("PICTURE", updated);
    if (!stored) throw AppError(L"This file type cannot store artwork: " + path, AppError::Kind::NotSupported);
  }
  bool saved = false;
  if (auto* mpeg = dynamic_cast<TagLib::MPEG::File*>(file)) {
    int types = TagLib::MPEG::File::ID3v2;
    if (mpeg->hasID3v1Tag()) types |= TagLib::MPEG::File::ID3v1;
    if (mpeg->hasAPETag()) types |= TagLib::MPEG::File::APE;
    saved = mpeg->save(types, TagLib::File::StripNone, KeptVersion(mpeg->ID3v2Tag(), mpeg->hasID3v2Tag()), TagLib::File::DoNotDuplicate);
  }
  else if (auto* wav = dynamic_cast<TagLib::RIFF::WAV::File*>(file)) {
    int types = TagLib::RIFF::WAV::File::ID3v2;
    if (wav->hasInfoTag()) types |= TagLib::RIFF::WAV::File::Info;
    saved = wav->save(static_cast<TagLib::RIFF::WAV::File::TagTypes>(types), TagLib::File::StripNone,
      KeptVersion(wav->ID3v2Tag(), wav->hasID3v2Tag()));
  }
  else if (auto* asf = dynamic_cast<TagLib::ASF::File*>(file)) {
    saved = asf->save();
  }
  else {
    throw AppError(L"Unsupported audio file: " + path, AppError::Kind::NotSupported);
  }
  if (!saved) throw AppError(L"The tags could not be written: " + path);
}

void VerifyTags(const std::wstring& path, const std::wstring& source, const MetadataEdit& edit)
{
  TagLib::FileRef ref(path.c_str(), false);
  const bool readable = !ref.isNull() && ref.tag();
  bool matches = readable;
  if (readable) {
    const TagLib::PropertyMap properties = ref.file()->properties();
    if (edit.title && Joined(properties, "TITLE") != *edit.title) matches = false;
    if (edit.artist && Joined(properties, "ARTIST") != *edit.artist) matches = false;
    if (edit.album && Joined(properties, "ALBUM") != *edit.album) matches = false;
    if (edit.artwork) {
      const TagLib::ByteVector wanted(edit.artwork->data(), static_cast<unsigned>(edit.artwork->size()));
      bool found = false;
      for (const TagLib::VariantMap& picture : ref.file()->complexProperties("PICTURE")) {
        if (picture.value("data").toByteVector() == wanted) found = true;
      }
      if (!found) matches = false;
    }
  }
  if (!matches) throw AppError(L"The requested tags could not be verified: " + source, AppError::Kind::InvalidData);
}

std::wstring Message(const std::exception_ptr& failure)
{
  return AudioFileEditor::Describe(failure);
}

} // namespace

// ===================== Entry =======================

struct FileEditTransaction::Entry {
  std::wstring source;
  std::wstring target;
  std::wstring temporary;
  std::wstring backup;
  std::optional<std::wstring> lyricsSource;
  std::optional<std::wstring> lyricsTarget;
  std::optional<std::wstring> lyricsText;
  std::optional<std::wstring> lyricsTemporary;
  std::optional<std::wstring> lyricsBackup;
  bool lyricsReplaced = false;
  bool staged = false;
  bool replaced = false;
  bool renamed = false;
  bool copiedLyrics = false;
  Stamp original;
  Stamp lyricsOriginal;

  Entry(std::wstring from, std::wstring to) : source(std::move(from)), target(std::move(to))
  {
    temporary = CombinePath(DirectoryName(source), L".wplayer-" + GuidCompact(NewGuid()) + Extension(source));
    backup = Unique(source, L".bak");
    original = ReadStamp(source);
  }

  void PrepareLyrics()
  {
    if (!lyricsTarget) return;
    lyricsTemporary = Unique(*lyricsTarget, L".tmp");
    lyricsBackup = Unique(*lyricsTarget, L".bak");
    lyricsOriginal = ReadStamp(*lyricsTarget);
  }

  void Stage(const MetadataEdit& edit)
  {
    if (lyricsTarget) {
      if (lyricsText) WriteNewFile(*lyricsTemporary, Narrow(*lyricsText));
      else CopyNew(*lyricsSource, *lyricsTemporary);
    }
    if (!edit.HasTags()) return;
    CopyNew(source, temporary);
    staged = true;
    WriteTags(temporary, edit);
    VerifyTags(temporary, source, edit);
  }

  void CheckUnchanged() const
  {
    if (!SameStamp(ReadStamp(source), original)) {
      throw AppError(L"The file changed while its edits were being prepared. Please try again:\n" + source);
    }
    if (lyricsTarget && !SameStamp(ReadStamp(*lyricsTarget), lyricsOriginal)) {
      throw AppError(L"The destination lyrics changed while preparing the edit. Please try again.");
    }
  }

  void Commit()
  {
    if (staged) {
      ReplaceWith(temporary, source, &backup);
      replaced = true;
    }
    if (source != target) {
      MoveWithoutOverwrite(source, target);
      renamed = true;
    }
    if (lyricsTarget) {
      if (lyricsOriginal.exists) {
        ReplaceWith(*lyricsTemporary, *lyricsTarget, &*lyricsBackup);
        lyricsReplaced = true;
      }
      else {
        MoveWithoutOverwrite(*lyricsTemporary, *lyricsTarget);
        copiedLyrics = true;
      }
    }
  }

  void Rollback()
  {
    std::vector<std::wstring> errors;
    try {
      if (copiedLyrics) DeleteIfPresent(*lyricsTarget);
      copiedLyrics = false;
      if (lyricsReplaced) {
        ReplaceWith(*lyricsBackup, *lyricsTarget, nullptr);
        lyricsReplaced = false;
      }
    }
    catch (...) {
      errors.push_back(Message(std::current_exception()));
    }
    try {
      if (renamed) {
        MoveWithoutOverwrite(target, source);
        renamed = false;
      }
      if (replaced) {
        ReplaceWith(backup, source, nullptr);
        replaced = false;
      }
    }
    catch (...) {
      errors.push_back(Message(std::current_exception()));
    }
    if (errors.empty()) return;
    std::wstring text;
    for (const std::wstring& error : errors) text += (text.empty() ? L"" : L"\n") + error;
    throw AppError(text);
  }
};

// ===================== Transaction =======================

/*****************************************************************************
 * FileEditTransaction::FileEditTransaction
 *
 * Every check that can refuse the edit runs before anything is written,
 * so these errors need no rollback and carry no "No file edits" prefix.
 *
 *****************************************************************************/
FileEditTransaction::FileEditTransaction(const std::vector<std::wstring>& paths, MetadataEdit request) : edit(std::move(request))
{
  std::vector<std::wstring> sources;
  for (const std::wstring& path : paths) {
    const std::wstring full = FullPath(path);
    const bool seen = std::any_of(sources.begin(), sources.end(), [&](const std::wstring& s) { return EqualsIgnoreCase(s, full); });
    if (!seen) sources.push_back(full);
  }
  const bool anyField = edit.fileName || edit.title || edit.artist || edit.album || edit.lyrics || edit.artwork;
  if (sources.empty() || !anyField) throw AppError(L"Select files and at least one field to change.");
  if (sources.size() > 1 && (edit.fileName || edit.title)) {
    throw AppError(L"File name and Title can only be edited for a single file.");
  }
  if (sources.size() > 1 && (edit.lyrics || edit.artwork)) {
    throw AppError(L"Downloaded lyrics and artwork must be applied to one file at a time.");
  }
  if (edit.lyrics) {
    if (Trim(*edit.lyrics).empty() || Narrow(*edit.lyrics).size() > Lyrics::MaximumBytes) {
      throw AppError(L"Lyrics must be nonempty and no larger than 2 MiB.", AppError::Kind::InvalidData);
    }
    Lyrics::Parse(*edit.lyrics);
  }
  if (edit.artwork) AudioFileEditor::ValidateArtwork(*edit.artwork);
  if (edit.fileName && !IsValidFileName(*edit.fileName)) {
    throw AppError(L"Enter a valid file name without its extension or folder path.");
  }
  for (const std::wstring& source : sources) {
    if (!AudioFiles::IsKnown(source)) throw AppError(L"Unsupported audio file: " + source, AppError::Kind::NotSupported);
    if (edit.HasTags() && AudioFiles::IsRaw(source)) {
      throw AppError(L"RAW/PCM files have no embedded Title, Artist or Album tags. Only their file name can be edited.",
        AppError::Kind::NotSupported);
    }
    const DWORD attributes = GetFileAttributesW(source.c_str());
    if (attributes == INVALID_FILE_ATTRIBUTES) ThrowFileError(GetLastError(), source);
    if (attributes & FILE_ATTRIBUTE_READONLY) throw AppError(L"The file is read-only: " + source);
    const std::wstring target = edit.fileName ? CombinePath(DirectoryName(source), *edit.fileName + Extension(source)) : source;
    if (!EqualsIgnoreCase(source, target) && PathExists(target)) {
      throw AppError(L"The name is already in use. No files were changed:\n" + target);
    }
    auto entry = std::make_unique<Entry>(source, target);
    const std::wstring oldLyrics = ChangeExtension(source, L".lrc");
    const std::wstring newLyrics = ChangeExtension(target, L".lrc");
    if (edit.lyrics) {
      entry->lyricsText = *edit.lyrics;
      entry->lyricsTarget = newLyrics;
      if (FileExists(newLyrics) && !edit.replaceLyrics) {
        throw AppError(L"Lyrics already exist. Select explicit replacement to overwrite the .lrc file.");
      }
    }
    else if (edit.fileName && !EqualsIgnoreCase(oldLyrics, newLyrics) && FileExists(oldLyrics)) {
      entry->lyricsSource = oldLyrics;
      entry->lyricsTarget = newLyrics;
      if (PathExists(newLyrics)) throw AppError(L"A lyrics file already uses the new name. No files were changed:\n" + newLyrics);
    }
    entry->PrepareLyrics();
    entries.push_back(std::move(entry));
  }
}

FileEditTransaction::~FileEditTransaction() = default;

void FileEditTransaction::Commit(const CancelToken& cancel)
{
  for (auto& entry : entries) {
    ThrowIfCancelled(cancel);
    entry->Stage(edit);
  }
  ThrowIfCancelled(cancel);
  for (auto& entry : entries) entry->CheckUnchanged();
  for (auto& entry : entries) entry->Commit();
  files.clear();
  for (auto& entry : entries) {
    files.push_back({ entry->source, entry->target, static_cast<long long>(FileSize(entry->target)) });
  }
}

std::vector<std::wstring> FileEditTransaction::Complete()
{
  return Cleanup(true);
}

std::vector<std::wstring> FileEditTransaction::Cleanup(bool committed)
{
  std::vector<std::wstring> warnings;
  for (auto& entry : entries) {
    std::vector<std::wstring> paths;
    if (entry->staged) paths.push_back(entry->temporary);
    if (committed || !entry->replaced) paths.push_back(entry->backup);
    if (entry->lyricsTemporary) paths.push_back(*entry->lyricsTemporary);
    if (entry->lyricsBackup && (committed || !entry->lyricsReplaced)) paths.push_back(*entry->lyricsBackup);
    for (const std::wstring& path : paths) {
      try {
        DeleteIfPresent(path);
      }
      catch (const AppError& error) {
        warnings.push_back(L"Could not remove temporary file " + path + L": " + error.Message());
      }
    }
  }
  return warnings;
}

void FileEditTransaction::Fail(std::exception_ptr failure)
{
  std::vector<std::wstring> errors;
  for (auto it = entries.rbegin(); it != entries.rend(); ++it) {
    Entry& entry = **it;
    try {
      entry.Rollback();
    }
    catch (...) {
      errors.push_back(L"Could not restore " + entry.source + L": " + Message(std::current_exception()) +
        L". Keep recovery backups, if present: " + entry.backup + (entry.lyricsBackup ? L"; " + *entry.lyricsBackup : L""));
    }
  }
  for (std::wstring& warning : Cleanup(false)) errors.push_back(std::move(warning));
  const std::wstring message = Message(failure);
  if (!errors.empty()) {
    std::wstring text = L"Editing failed: " + message + L"\n";
    for (const std::wstring& error : errors) text += L"\n" + error;
    throw AppError(text);
  }
  bool cancelled = false;
  try {
    std::rethrow_exception(failure);
  }
  catch (const Cancelled&) {
    cancelled = true;
  }
  catch (...) {
  }
  if (cancelled) throw Cancelled();
  throw AppError(L"No file edits were kept. " + message);
}

// ===================== Helpers =======================

namespace AudioFileEditor {

FileEditResult Apply(const std::vector<std::wstring>& paths, const MetadataEdit& edit,
  const std::function<void(const std::vector<EditedFile>&)>& saveReferences, const CancelToken& cancel)
{
  FileEditTransaction transaction(paths, edit);
  FileEditResult result;
  try {
    transaction.Commit(cancel);
    result.files = transaction.Files();
    if (saveReferences) saveReferences(result.files);
  }
  catch (...) {
    transaction.Fail(std::current_exception());
  }
  result.warnings = transaction.Complete();
  return result;
}

/*****************************************************************************
 * ValidateArtwork
 *
 * Decoding every pixel catches truncated pictures before they are written
 * into a tag, where they would only fail later in every player.
 *
 *****************************************************************************/
void ValidateArtwork(const std::string& bytes)
{
  if (bytes.empty() || bytes.size() > 8 * 1024 * 1024) {
    throw AppError(L"Artwork exceeds the 8 MiB limit or is empty.", AppError::Kind::InvalidData);
  }
  ComPtr<IWICImagingFactory> factory;
  const HRESULT created = CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory));
  if (FAILED(created)) throw AppError(L"WIC is unavailable: " + SystemMessage(static_cast<DWORD>(created)));
  ComPtr<IWICStream> stream;
  CheckWic(factory->CreateStream(&stream));
  CheckWic(stream->InitializeFromMemory(reinterpret_cast<BYTE*>(const_cast<char*>(bytes.data())), static_cast<DWORD>(bytes.size())));
  ComPtr<IWICBitmapDecoder> decoder;
  CheckWic(factory->CreateDecoderFromStream(stream.Get(), nullptr, WICDecodeMetadataCacheOnDemand, &decoder));
  GUID container{};
  CheckWic(decoder->GetContainerFormat(&container));
  UINT frames = 0;
  CheckWic(decoder->GetFrameCount(&frames));
  ComPtr<IWICBitmapFrameDecode> frame;
  CheckWic(decoder->GetFrame(0, &frame));
  UINT width = 0, height = 0;
  CheckWic(frame->GetSize(&width, &height));
  const bool supported = container == GUID_ContainerFormatJpeg || container == GUID_ContainerFormatPng;
  if (!supported || frames != 1 || width == 0 || height == 0 || width > 4096 || height > 4096) CheckWic(E_INVALIDARG);
  ComPtr<IWICFormatConverter> converter;
  CheckWic(factory->CreateFormatConverter(&converter));
  CheckWic(converter->Initialize(frame.Get(), GUID_WICPixelFormat32bppBGRA, WICBitmapDitherTypeNone, nullptr, 0, WICBitmapPaletteTypeCustom));
  std::vector<BYTE> pixels(static_cast<size_t>(width) * height * 4);
  CheckWic(converter->CopyPixels(nullptr, width * 4, static_cast<UINT>(pixels.size()), pixels.data()));
}

std::wstring Describe(std::exception_ptr failure)
{
  try {
    std::rethrow_exception(failure);
  }
  catch (const AppError& error) {
    return error.Message();
  }
  catch (const Cancelled&) {
    return L"The operation was canceled.";
  }
  catch (const std::bad_alloc&) {
    return L"Insufficient memory to continue the execution of the program.";
  }
  catch (const std::exception& error) {
    return Widen(error.what());
  }
  catch (...) {
    return L"An unexpected error occurred.";
  }
}

} // namespace AudioFileEditor

} // namespace wplayer
