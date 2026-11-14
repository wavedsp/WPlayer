/************************************************************************
 *
 *  WPlayer - Main window file editing
 *
 *  FILE:      mainediting.cpp
 *
 *  PURPOSE:   1.x MainWindow.FileEditing: the property, fetch property
 *             and playlist fetch dialogs and the edit transaction that
 *             releases the files, rewrites them on a worker thread and
 *             updates every playlist that refers to them.
 *
 *  Update:    2026.11 Native Win32 port (2.0.0)
 *
 ************************************************************************/

#include "mainwindow.h"

#include "dialogs.h"

#include <algorithm>

namespace wplayer {

namespace {

bool ContainsPath(const std::vector<std::wstring>& paths, const std::wstring& path)
{
  return std::any_of(paths.begin(), paths.end(), [&](const std::wstring& item) { return EqualsIgnoreCase(item, path); });
}

bool IsCancellation(std::exception_ptr failure)
{
  try {
    std::rethrow_exception(failure);
  }
  catch (const Cancelled&) {
    return true;
  }
  catch (...) {
    return false;
  }
}

} // namespace

// ===================== Dialogs =======================

void MainWindow::EditSelectedFiles()
{
  const std::vector<TrackPtr> tracks = table.Selected();
  if (tracks.empty() || editingFiles) return;
  const TrackPtr& current = playback->Current();
  const bool closesPlayback = current && std::any_of(tracks.begin(), tracks.end(),
    [&](const TrackPtr& track) { return EqualsIgnoreCase(track->filePath, current->filePath); });
  Dialogs::EditFileProperties(hwnd, tracks, closesPlayback,
    [this, tracks](MetadataEdit edit, CancelToken token) { return EditFiles(tracks, std::move(edit), std::move(token)); });
}

void MainWindow::FetchProperty()
{
  const TrackPtr track = propertyFetchTrack ? propertyFetchTrack : selectedTrack;
  if (!track || editingFiles) return;
  lookup.SetNetEase(settings.netEaseLyrics);
  Dialogs::FetchProperty(hwnd, track, lookup,
    [this, track](MetadataEdit edit, CancelToken token) { return EditFiles({ track }, std::move(edit), std::move(token)); });
}

void MainWindow::FetchPlaylist()
{
  if (!selectedPlaylist || editingFiles) return;
  const std::vector<TrackPtr> tracks = selectedPlaylist->tracks;
  lookup.SetNetEase(settings.netEaseLyrics);
  Dialogs::FetchPlaylist(hwnd, tracks, lookup,
    [this](TrackPtr track, MetadataEdit edit, CancelToken token) { return EditFiles({ track }, std::move(edit), std::move(token)); });
}

// ===================== Edit transaction =======================

/*****************************************************************************
 * MainWindow::EditFiles
 *
 * One edit at a time. Whatever happens, the window afterwards reflects
 * the files as they now are, and a track end that arrived while the
 * playing file was released is acted on.
 *
 *****************************************************************************/
Task MainWindow::EditFiles(std::vector<TrackPtr> tracks, MetadataEdit edit, CancelToken token)
{
  ThrowIfCancelled(token);
  if (editingFiles) throw AppError(L"Another file edit is already running.");
  std::vector<std::wstring> paths;
  for (const TrackPtr& track : tracks) {
    if (!ContainsPath(paths, track->filePath)) paths.push_back(track->filePath);
  }
  editingFiles = true;
  RefreshFileCommands();
  std::exception_ptr failure;
  try {
    co_await CommitEdit(std::move(paths), std::move(edit), token);
  }
  catch (...) {
    failure = std::current_exception();
  }
  editingFiles = false;
  RefreshFileCommands();
  if (selectedPlaylist) fileHeader.SetHeading(selectedPlaylist->name, selectedPlaylist->Summary());
  table.Refresh();
  RefreshInfo();
  UpdatePlayback();
  if (!closing) ReloadTrackMedia();
  const bool advance = advanceAfterEdit && !closing;
  advanceAfterEdit = false;
  if (advance) StartOperation(Advance(false, true));
  if (failure) std::rethrow_exception(failure);
}

/*****************************************************************************
 * MainWindow::CommitEdit
 *
 * Playback and the artwork and lyrics readers let go of the files first,
 * since a committed rename or rewrite needs them unopened. The file work
 * runs on worker threads; the playlists are updated on this thread
 * between the commit and the cleanup, so a failed playlist save rolls the
 * files back too.
 *
 *****************************************************************************/
Task MainWindow::CommitEdit(std::vector<std::wstring> paths, MetadataEdit edit, CancelToken token)
{
  const TrackPtr current = playback->Current();
  if (current && ContainsPath(paths, current->filePath)) {
    co_await playback->CloseAndWait();
    playingPlaylist = nullptr;
    UpdatePlayback();
  }
  artworkToken->store(true);
  lyricsToken->store(true);
  while (pendingMediaLoads > 0) co_await Background([] { Sleep(15); });
  SetProgress(L"Saving properties for " + std::to_wstring(paths.size()) + L" file(s)...");

  std::exception_ptr failure;
  std::vector<std::wstring> warnings;
  size_t edited = 0;
  try {
    std::unique_ptr<FileEditTransaction> transaction =
      co_await Background([paths, edit] { return std::make_unique<FileEditTransaction>(paths, edit); });
    FileEditTransaction* work = transaction.get();
    std::exception_ptr commitFailure;
    try {
      co_await Background([work, token] { work->Commit(token); });
      SaveReferences(work->Files(), paths, edit);
    }
    catch (...) {
      commitFailure = std::current_exception();
    }
    if (commitFailure) co_await Background([work, commitFailure] { work->Fail(commitFailure); });
    edited = work->Files().size();
    warnings = co_await Background([work] { return work->Complete(); });
  }
  catch (...) {
    failure = std::current_exception();
  }
  if (failure) {
    if (IsCancellation(failure)) ShowRestingStatus();
    else SetStatus(L"File editing failed: " + AudioFileEditor::Describe(failure));
    std::rethrow_exception(failure);
  }
  SetStatus(L"Updated " + std::to_wstring(edited) + L" audio file(s)");
  if (!warnings.empty()) {
    SetStatus(L"Updated " + std::to_wstring(edited) + L" audio file(s); temporary-file cleanup needs attention");
    std::wstring text;
    for (const std::wstring& warning : warnings) text += (text.empty() ? L"" : L"\n") + warning;
    MessageBoxW(hwnd, text.c_str(), L"Edits saved - cleanup warning", MB_OK | MB_ICONWARNING);
  }
}

/*****************************************************************************
 * MainWindow::SaveReferences
 *
 * Points every track of every playlist that names an edited file at its
 * new path and tags, then saves those playlists. If one cannot be saved,
 * the tracks get their old values back and the playlists are saved again,
 * and the error goes to the transaction, which then restores the files.
 *
 *****************************************************************************/
void MainWindow::SaveReferences(const std::vector<EditedFile>& files, const std::vector<std::wstring>& paths, const MetadataEdit& edit)
{
  struct Original {
    TrackPtr track;
    std::wstring filePath, title, artist, album;
    long long size = 0;
  };
  std::vector<PlaylistPtr> affected;
  std::vector<Original> originals;
  for (const PlaylistPtr& playlist : playlists) {
    bool refers = false;
    for (const TrackPtr& track : playlist->tracks) {
      if (!ContainsPath(paths, track->filePath)) continue;
      originals.push_back({ track, track->filePath, track->title, track->artist, track->album, track->size });
      refers = true;
    }
    if (refers) affected.push_back(playlist);
  }
  for (const Original& original : originals) {
    const auto file = std::find_if(files.begin(), files.end(),
      [&](const EditedFile& item) { return EqualsIgnoreCase(item.originalPath, original.filePath); });
    if (file == files.end()) throw AppError(L"The edited file list does not include " + original.filePath + L".");
    Track& track = *original.track;
    track.filePath = file->filePath;
    track.size = file->size;
    if (edit.title) track.title = *edit.title;
    if (edit.artist) track.artist = *edit.artist;
    if (edit.album) track.album = *edit.album;
  }
  std::optional<std::wstring> error;
  try {
    for (const PlaylistPtr& playlist : affected) store.Save(*playlist);
  }
  catch (const AppError& failure) {
    error = failure.Message();
  }
  if (!error) return;
  for (const Original& original : originals) {
    Track& track = *original.track;
    track.filePath = original.filePath;
    track.title = original.title;
    track.artist = original.artist;
    track.album = original.album;
    track.size = original.size;
  }
  std::wstring message = *error;
  for (const PlaylistPtr& playlist : affected) {
    try {
      store.Save(*playlist);
    }
    catch (const AppError& failure) {
      message += L"\nCould not restore playlist " + playlist->name + L": " + failure.Message();
    }
  }
  throw AppError(message);
}

} // namespace wplayer
