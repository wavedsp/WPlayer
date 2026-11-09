/************************************************************************
 *
 *  WPlayer - Audio file property editing
 *
 *  FILE:      editor.h
 *
 *  PURPOSE:   The 1.x AudioFileEditor transaction: tags, renames and .lrc
 *             sidecars are staged beside the originals, committed with
 *             recovery backups, and rolled back if the commit or the
 *             playlist saves fail. Audio payloads are never decoded.
 *
 *  Update:    2026.11 Native Win32 port (2.0.0)
 *
 ************************************************************************/

#pragma once

#include "util.h"

#include <exception>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace wplayer {

// An unset field is left untouched; a set, empty Title/Artist/Album clears that tag.
struct MetadataEdit {
  std::optional<std::wstring> fileName;   // without folder or extension
  std::optional<std::wstring> title;
  std::optional<std::wstring> artist;
  std::optional<std::wstring> album;
  std::optional<std::wstring> lyrics;     // written as the .lrc sidecar
  std::optional<std::string> artwork;     // JPEG or PNG bytes for the front cover
  bool replaceLyrics = false;
  bool replaceArtwork = false;

  bool HasTags() const { return title || artist || album || artwork; }
};

struct EditedFile {
  std::wstring originalPath;
  std::wstring filePath;
  long long size = 0;
};

struct FileEditResult {
  std::vector<EditedFile> files;
  std::vector<std::wstring> warnings;
};

/*****************************************************************************
 * FileEditTransaction
 *
 * Split into steps so the playlist updates between commit and cleanup can
 * run on the UI thread while the file work runs on a worker:
 *   constructor (plan) -> Commit -> [save references] -> Complete
 * and on any failure after the constructor, Fail, which rolls back and
 * throws the error to report.
 *
 *****************************************************************************/
class FileEditTransaction {
public:
  // Validates the edit and the destination names; nothing is written yet.
  FileEditTransaction(const std::vector<std::wstring>& paths, MetadataEdit edit);
  ~FileEditTransaction();
  FileEditTransaction(const FileEditTransaction&) = delete;
  FileEditTransaction& operator=(const FileEditTransaction&) = delete;

  // Stages every file, checks the originals did not change meanwhile, then commits.
  void Commit(const CancelToken& cancel);
  const std::vector<EditedFile>& Files() const { return files; }
  // Removes temporary files and backups; returns cleanup warnings.
  std::vector<std::wstring> Complete();
  // Restores every committed file and throws the resulting error (Cancelled
  // is rethrown as is when the rollback itself succeeded).
  [[noreturn]] void Fail(std::exception_ptr failure);

private:
  struct Entry;
  std::vector<std::wstring> Cleanup(bool committed);
  MetadataEdit edit;
  std::vector<std::unique_ptr<Entry>> entries;
  std::vector<EditedFile> files;
};

namespace AudioFileEditor {
// The whole transaction on the calling thread; saveReferences runs between commit and cleanup.
FileEditResult Apply(const std::vector<std::wstring>& paths, const MetadataEdit& edit,
  const std::function<void(const std::vector<EditedFile>&)>& saveReferences, const CancelToken& cancel = nullptr);
// A single JPEG or PNG frame of at most 4096x4096 that decodes completely; throws AppError otherwise.
void ValidateArtwork(const std::string& bytes);
// The text an exception carries, for status lines and dialogs.
std::wstring Describe(std::exception_ptr failure);
} // namespace AudioFileEditor

} // namespace wplayer
