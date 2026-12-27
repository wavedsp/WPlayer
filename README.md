# WPlayer

A playlist-focused audio player for Windows, with a traditional desktop layout
similar to WinSap. WPlayer 2.0 is a native Win32 C++20 application: Direct2D and
DirectWrite draw the UI, and a native C++ streaming engine handles audio through
Windows codecs and WASAPI, with no third-party audio engine. It needs no .NET
runtime and starts directly. The separate TagLib `tag.dll` is used only for
metadata reading and editing.

WPlayer 2.0 reads and writes the same `%USERPROFILE%\.wplayer` library as 1.x:
the `*.playlist.json` files and `settings.json` keep their field names and
meanings, so 1.x and 2.0 can be used alternately on the same data. Settings
fields that 2.0 does not know are preserved when it saves.

The 1.x WPF sources (`src\WPlayer`) and their test project (`tests\WPlayer.Tests`)
remain in the tree as the behavioral reference for the port. They are no longer
built or shipped; `src\WPlayer\wplayer.svg` and `tools\generate-icon.ps1` remain
the icon sources.

## License

WPlayer's own code is distributed under the **MIT License**, like WinSap.
See `LICENSE`, also included beside the executable in build and published output.

Third-party components retain their own licenses; WPlayer's MIT license does not
relicense them. TagLib 2.3.2 is **LGPL-2.1** (or MPL-1.1), supplied as a separate,
unmodified `tag.dll` built from the pinned upstream release; WPlayer links to it
dynamically, so it can be replaced with a compatible build. Its license,
attribution and source locations are in `licenses\TagLib-LGPL-2.1.txt` and
`licenses\TagLib-NOTICE.txt`; the header-only utfcpp library used to build it is
covered by `licenses\utfcpp-LICENSE.txt`. `licenses\native-dependencies.json`
records the exact source URLs and SHA-256 hashes. Keep these notices and observe
the LGPL distribution requirements when redistributing the library.

## Run and build

Launch `bin\wplayer.exe`. Copy the **entire `bin` folder** when moving WPlayer
to another computer: keep `tag.dll`, `wplayer.ico`, `LICENSE` and the `licenses`
folder with the executable. WPlayer uses a statically linked C++ runtime, so no
.NET or Visual C++ runtime installation is needed.
Requires x64 Windows 10/11; Windows on ARM PCs use the native ARM64 build from
`bin-arm64` (same layout). Windows N editions need the Windows Media Feature
Pack for the native codecs.

Run the build scripts in PowerShell 7 (`pwsh`). The `powershell` command always
starts Windows PowerShell 5.1, even from a PowerShell 7 terminal; only the icon
generator below uses it.

Building requires Visual Studio 2022 or newer, or Build Tools, with **Desktop development
with C++** (MSVC, a Windows SDK and its bundled CMake). No .NET SDK is
needed. `build.ps1` and `get-dependencies.ps1` pick the CMake generator for the
Visual Studio found and the newest installed MSVC with an x64 compiler; when either
changes, `out\` is reconfigured from scratch (see `out\wplayer-toolset.txt`).
`build.ps1` first runs `get-dependencies.ps1`, which downloads the TagLib
2.3.2 and utfcpp 4.2.1 source archives pinned in `native-dependencies.json`,
verifies their SHA-256 hashes, and builds `tag.dll` once into the git-ignored
`native\` folder. CMake then builds into the git-ignored `out\` folder.

When the Visual Studio component **MSVC C++ ARM64/ARM64EC build tools**
(`Microsoft.VisualStudio.Component.VC.Tools.ARM64`) is installed, `build.ps1`
also builds a native ARM64 WPlayer: an ARM64 `tag.dll` goes to `native\arm64`,
the app to `out-arm64`, and `-Publish` stages it in `bin-arm64`. Without those
tools it prints a warning and builds x64 only; `-NoArm64` skips it. ARM64 tests
cannot run on an x64 PC, so `-Test` covers the x64 build. On ARM64, WPlayer
looks for WinSap's `bin\arm64` build before the x64 one.

Each archive is taken, in order, from the `artifacts\downloads` cache, from the
folder named by the `WAVEDSP_DEPS_MIRROR` environment variable, or from its
pinned URL, always checked against the pinned SHA-256. If a pinned archive has
disappeared upstream, the newest release is downloaded instead (checked against
GitHub's published digest when there is one), a warning says so, and the choice
is recorded in `artifacts\downloads\resolved-dependencies.json` so later builds
reuse it. Pin it in `native-dependencies.json` and update the notices once it is
tested. If nothing can be downloaded, the build stops with an error listing what
was tried and which file to restore. Keep a copy of `artifacts\downloads` (or a
mirror folder) so old releases can always be rebuilt. Set `GITHUB_TOKEN` if the
GitHub API rate limit is hit.

```powershell
.\build.ps1                  # Release build in out\Release
.\build.ps1 -Test            # Build and run the native ctest suites
.\build.ps1 -Publish         # Stage wplayer.exe, tag.dll, icon and licenses in bin (and bin-arm64)
.\build.ps1 -NoArm64         # x64 only
.\build.ps1 -Portable        # Compatibility alias for -Publish
.\build.ps1 -Configuration Debug -Test
```

The x64 publish also puts `WPlayer_wlx.zip`, the Total Commander plugin, in `bin`.
The installer leaves it out.

`-Publish` empties `bin` first, so files from a 1.x publish (`wplayer.dll`,
`TagLibSharp.dll`, runtime files) never remain beside the native executable,
and it fails if any .NET file is found. Open the `wplayer` folder in Visual
Studio (CMake) to edit and debug, or run the tests directly with
`ctest --test-dir out -C Release --output-on-failure`.

The application icon keeps WinSap's red waveform inside a single four-color
ring, with equal green, light-orange, red and blue quarters and gradient lighting.
The editable vector source is `src\WPlayer\wplayer.svg`. Regenerate the
multi-resolution Windows icon after editing it with
`powershell.exe -STA -NoProfile -File .\tools\generate-icon.ps1`, then copy
`src\WPlayer\wplayer.ico` to `src\Win32\wplayer.ico`, which the native resource
script embeds. The generator uses the WPF renderer built into Windows
PowerShell; no image editor is required.

## WaveDSP Audio installer

`artifacts\installer\wavedsp-audio-setup-<version>-x64.exe` installs both applications.
The audio bundle contains WinSap and WPlayer; the `wavedsp-audio`
filename distinguishes it from the `wavedsp-vista` image/video bundle.
Windows Installed apps lists this bundle as **WaveDSP Audio (WPlayer and WinSap)**,
separately from **WaveDSP WVista (WinIPV and WinVMP)**. The existing registration identity is retained
for upgrades from 1.x.
The setup wizard defaults to **All users** at `C:\Program Files\wavedsp`
(administrator permission required). Choose **Only me** to use
`%LOCALAPPDATA%\Programs\wavedsp` without elevation, or select another folder.
Each installation contains separate `WinSap` and `WPlayer` subfolders, desktop
shortcuts for both apps, and a WaveDSP Start menu folder. The installed WPlayer
can find the sibling WinSap executable for **Open in WinSap**.
Setup and uninstall use WPlayer's current icon. Desktop and Start menu shortcuts
explicitly use content-hashed icon filenames, so changed artwork gets a fresh
Shell cache entry even when the application version is unchanged. Setup also
notifies the Shell to refresh its icon cache. The unversioned `wplayer.ico` and
`winsap.ico` copies remain available for older pinned shortcuts. If an existing
taskbar pin still shows stale artwork after closing the app and reinstalling,
unpin it and pin the updated Start menu shortcut once. Setup does not edit pins
or delete Windows' icon-cache files.

Neither application needs a separate runtime, so setup has no prerequisite step
and downloads nothing. Both applications are native and use a static C++
runtime. Upgrading from 1.x replaces the WPlayer files listed in the old
installation's payload; a .NET Desktop Runtime that 1.x setup installed stays
installed for other apps and can be removed separately.
This build is unsigned, so Windows may show an unknown-publisher warning.

Build from this repository with the Visual Studio tools described above; the
sibling `..\winsap` repository is required.
Keep the three independent repositories in this layout (the parent folder is
not a combined Git repository):

```text
C:\projects\wavedsp\
    winsap\
    wplayer\
    wvista\
```

Run from `C:\projects\wavedsp\wplayer`:

```powershell
.\build-installer.ps1                 # Build both apps and package Release x64
.\build-installer.ps1 -Version 2.0.1   # Override the installer version (must match wplayer.exe)
.\build-installer.ps1 -SkipBuild       # Package existing bin and WinSap Release output
.\build-installer.ps1 -Architecture ARM64  # Windows on ARM installer from bin-arm64 and WinSap's ARM64 build
```

The script uses an installed NSIS compiler or downloads a SHA-256-verified
portable NSIS 3.13 into `artifacts\installer-tools` (the newest portable NSIS
if 3.13 has disappeared), without installing system tools.
Setup and a SHA-256 payload manifest are written to `artifacts\installer`.
Use `-WinSapRoot` or `-CompilerPath` to override those inputs.

The default WinSap path is resolved relative to this script, not the current
working directory or an old `C:\projects\winsap` checkout. A normal installer
build runs `build.ps1 -Publish` and builds the sibling WinSap solution,
then packages `bin` and that checkout's `bin\x64\Release\winsap.exe` and icon.
`-Architecture ARM64` packages `bin-arm64` and `bin\arm64\Release\winsap.exe`
instead, into `wavedsp-audio-setup-<version>-arm64.exe` (manifest
`wavedsp-audio-<version>-arm64-manifest.json`). Each installer checks that its
binaries are of its architecture and refuses to run on the other kind of Windows;
both install the same product, so one replaces the other.
Missing WinSap inputs, an incomplete `bin`, a `bin` still holding 1.x .NET
files, or a `wplayer.exe` whose version differs from `-Version` fail explicitly.
The version is set in one place, the three numbers in `src\Win32\version.h`.
The About dialog, VERSIONINFO, CMake's `project(VERSION)`, the manifest and
the installer's default `-Version` all take it from there.
Use the normal build for releases. `-SkipBuild` intentionally reuses existing
published WPlayer and WinSap binaries, which may be stale after source changes.

For silent deployment, use `/S /CURRENTUSER` or run elevated with `/S /ALLUSERS`.
An optional `/D=absolute install path` must be the last argument.
Unelevated silent all-users installation returns
**740**; locked or unwritable existing application files return **1618**.
Uninstall through Windows Installed apps, the Start menu, or `Uninstall.exe`.
Uninstall removes packaged files and shortcuts, but preserves user-added files,
playlists, settings and audio files.
In particular, uninstall never removes or modifies `%USERPROFILE%\.wplayer`,
`%USERPROFILE%\.wvista` or `HKCU\Software\WangTian\WinSap`.

Installer verification uses unique per-user registration and shortcut names,
checks that the wizard has no prerequisite page, installs to a path containing
spaces and Unicode, checks payload hashes, the native payload and native
startup (no .NET runtime loaded, bundled `tag.dll`), and exercises safe uninstall:

```powershell
$package = .\build-installer.ps1 -KeepStaging
.\installer\test-installer.ps1 -Staging $package.Staging -Compiler $package.Compiler
```

Run this interactive-desktop test unelevated. The installed WPlayer is launched
with `USERPROFILE` pointing at a test folder, so the personal library is not
touched. It verifies the all-users default and elevation-required failure path
without performing a machine-wide installation. Test artifacts and retained
staging are reported for inspection.

## Source control

Commit source, CMake and build/installer scripts, `native-dependencies.json`,
tests, SVG/ICO artwork, `LICENSE` and third-party notices. The checked-in
`.gitignore` excludes `.vs`, all `bin`/`obj` directories, the CMake `out`
folder, the downloaded and built dependencies in `native`, `artifacts`
(including installers and downloaded tools), and `*.user` settings. Do not
force-add these generated files. None of the generated DLLs belongs in the
source repository. Distribute built packages separately from source, for
example as release assets.
## Library and layout

On startup WPlayer creates `%USERPROFILE%\.wplayer` if necessary and loads its
`*.playlist.json` files. Playlists are saved immediately, with atomic replacement.
Only one WPlayer instance runs per Windows user/session. Starting it again
requests activation of the existing window, restoring it if minimized.
The position bar supports click-to-seek and dragging without a rectangular
focus outline; releasing a seek returns keyboard focus to Play.
Names are independent of filenames, so renaming a list never changes its identity.
Settings (including the selected list, volume, mode, raw format and appearance) are stored in
`settings.json`. Malformed playlists are reported and left on disk.
The last successfully played track and its playlist are remembered separately
from browsing selections, and selected on the next launch without autoplay.
Each playlist also remembers its own selected file and playback position (the
200 most recently used playlists are kept in `settings.json`). Switching to
another list and back reselects that list's file instead of the first one, and
playing the remembered file resumes where it was left; Stop resets the position.
If the saved entry was removed, WPlayer selects an available playlist/file instead.
The window size, position, maximized state and both panel dividers are saved on
exit and restored at startup. A minimized window reopens normally (or maximized
if it was maximized before minimizing); Windows brings an off-screen saved window
back into view when the monitor layout changes.
WPlayer does not create registry keys for configuration. Follow system only reads
Windows' existing app-theme preference.

- **Playlist panel (left):** `+` opens a new-playlist dialog with a name field,
  `+ Add Files`, and a drag-and-drop file list. Each playlist's `...` menu provides
  rename and delete.
  Drag a playlist name above or below another playlist to change their order.
  The custom order is saved in `settings.json` and restored on the next launch.
- **File panel (upper right):** `+` or drag-and-drop adds files to the selected
  list. The table shows sequence number, filename, title, artist, duration, album
  and type. The recycle button removes that entry, not the source audio file.
  Right-click offers playback, Open in WinSap, Show in Explorer, file-property editing, move up/down,
  and removal of multiple selected entries. Sorting columns only changes the
  display; sequence numbers define playback order. Drag rows to reorder files,
  including a multi-selection as one block; drop below the rows to move to the end.
  An accent-colored insertion line shows the destination, and hovering near an edge
  scrolls the list. Reordering is saved immediately and does not interrupt playback.
  Dragging or move up/down clears display-only column sorting.
  On a touch screen, one finger moves a playlist or file list that is longer than its
  panel; to reorder rows there by finger, start the drag sideways.
- **Info panel (lower right):** four lines for title, artist/album, format and
  path, without a redundant heading. Embedded cover art is read asynchronously
  from file tags, with the Windows thumbnail handler as a fallback, and displayed in a square beside those lines,
  aligned with their top and bottom. Files without artwork have no placeholder.
  Long lines use ellipses; hover for the full text. The playback toolbar stays
  along the bottom. Both dividers can be resized. The toolbar shows the
  actual playing file even when you browse a different playlist.
  Click that now-playing name to select and scroll to its playlist entry and
  show its information, artwork and synchronized lyrics without interrupting playback.
  Minimum window dimensions account for the current playlist-panel width so
  the file-panel `+` and playback controls remain fully visible.
  The downward chevron beside the playing filename folds the information area,
  hiding the four metadata lines, artwork and lyrics. Only the playing filename,
  playback state and controls remain; the file list uses the freed space.
  The upward chevron expands the area and restores the information-panel divider.
  Use **Options > Show lyrics** to hide just the lyrics while retaining metadata
  and artwork. Information is expanded and lyrics are enabled by default, including
  for older settings files. Both choices are remembered independently; expanding
  information does not override a hidden-lyrics preference.

Duplicate paths in one playlist are ignored. The same audio file may appear in
different playlists. Missing or unplayable files produce visible errors; playback
does not silently skip them. Metadata comes from Windows file properties, with
TagLib also reading WAV tags that Windows does not expose consistently.
Untagged files have empty title/artist/album columns.

## Editing file properties

Select files and click the pencil immediately to the right of the file-panel `+`,
or choose **Edit file properties** from the row context menu. For a single file,
edit **File name**, **Title**, **Artist** and **Album**. For multiple files, **File
name and Title are disabled**; Artist and Album can each be replaced with the same
value across the selection.

Check only the fields to change; unchecked fields remain untouched. A checked,
empty Title, Artist or Album clears that tag. File name is entered without its
extension, which is preserved. RAW/PCM has no embedded tag storage, so only
single-file renaming is available for those formats.

Saving writes WAV/MP3/WMA metadata into the actual files without decoding or
re-encoding audio. Detected formats (FLAC, M4A and so on) can be renamed; a tag
edit on them is reported as unsupported and leaves the file unchanged. Audio
payloads, embedded artwork, lyrics and unrelated tags are preserved. Work is prepared on temporary copies beside the originals, with
recovery backups retained until all affected playlists have saved successfully.
Ordinary staging, commit or playlist-save failures roll back the operation;
unrecoverable rollback or cleanup errors explicitly identify recovery files.
Existing files are never overwritten by a rename. A matching `.lrc` is copied
to the renamed basename without removing the original, which another audio
file may share; an existing destination `.lrc` blocks the rename.

Every playlist reference to an edited file is updated, retaining track identity
and remembered selection. Editing the currently open file stops playback and
waits for the native engine to release it; the editor warns about this before
saving. Playback is not restarted automatically.

## Online properties, lyrics and pictures

Nothing is fetched at startup, on import, selection or playback. Click the
**refresh icon** after `+` and the pencil to open the current playlist's lookup
confirmation window. **Fetch confident matches** checks files one at a time,
reports updated/skipped/failed files and picture warnings, and supports cancellation.
Completed files remain saved if cancelled.

Automatic updates require an exact normalized title and artist, duration within
three seconds, and an exact known album if supplied. Conflicting album candidates,
unknown artists/durations, conflicting live/remix versions and other uncertain matches are left
for review. Filename hints recognize `Artist - Title` and clear track-number
prefixes. Automatic fetching never renames files, replaces existing `.lrc` files
or embedded lyrics, or replaces existing pictures.

Right-click a row and choose **Fetch property** to review possible matches and
lyrics versions. Selecting a match fills editable **File name, Title, Artist,
Album** fields. Check only the fields to write. File name keeps its extension.
**Refresh lyrics list** searches with the edited title, artist and album;
editing these fields clears stale lyric selections. Select a lyric version to
preview it. Saving lyrics explicitly replaces the destination `.lrc` sidecar;
the optional picture checkbox explicitly replaces the front cover while preserving
other picture types. Cancelling the dialog makes no changes.

This is an independent implementation inspired by LXMusic's normalized-name,
artist, album and duration matching, not an embedded copy of LXMusic or its
private/encrypted music-provider integrations. LRCLIB supplies candidate metadata
and timed/plain lyrics; MusicBrainz release search and Cover Art Archive supply
album pictures. Catalog coverage and service availability differ from LXMusic.
Similarity scores are ranking aids, not calibrated confidence probabilities.
Only song names, artist and album search terms are sent; duration is compared
locally. Audio files, full paths and playlist/settings JSON files are not uploaded. Requests are
HTTPS-only, cancellable, time/size bounded, and MusicBrainz requests are spaced
at least 1.1 seconds apart. Service errors are reported, not treated as no matches.
Use downloaded content only where you have the necessary rights.

**Optional NetEase Cloud Music lyrics** (off by default): enable
**Also search NetEase Cloud Music for lyrics** under **Options > Settings**, stored as `"NetEaseLyrics": true` in
`settings.json`. Lookups then also query `music.163.com` in parallel with LRCLIB;
NetEase rows are tagged `[NetEase]`, and lyrics are fetched for the five best
NetEase matches only. Only the title and artist are sent to NetEase. NetEase has
no official public API: WPlayer uses its unofficial, undocumented web endpoints
(`/api/cloudsearch/pc` and `/api/song/lyric`), which may change, be rate-limited or
stop working at any time, and whose use may be subject to NetEase's terms. If
either service fails, the other's results are still shown. Automatic playlist
fetching still lets an exact LRCLIB match decide the title, artist and album,
using NetEase only for that song's missing lyrics or when LRCLIB has no exact match.

Fetched metadata/pictures use the same TagLib transaction as manual edits,
without decoding or re-encoding audio. Sidecar lyrics participate in staging,
backup and rollback together with audio and playlist updates. RAW/PCM can receive
an `.lrc` sidecar and a single-file rename, but has no embedded metadata/artwork.
No provider account, API key, browser cookies or extra player engine is needed.

Provider documentation: `https://lrclib.net/docs`,
`https://musicbrainz.org/doc/MusicBrainz_API`,
`https://musicbrainz.org/doc/Cover_Art_Archive/API`.

## Appearance

Use **Options > Settings** to select **Blue, Green, Red, Purple or Grey**.
Playback control icons use accent-colored lines on transparent backgrounds.
Playback-position and volume sliders, as well as playlist/file selection, follow
the matching accent. Choose **Light**, **Dark** or **Follow
system**; Follow system also responds to Windows app-theme changes while WPlayer
is open. Save applies the choices immediately and restores them on the next run.
File and playlist popup menus use the same palette throughout, without a separate
light-colored icon gutter behind their labels.
The application and taskbar icon use the WinSap flower logo with its grey
background made transparent, packaged at multiple sizes for Windows DPI scaling.
**Help > About WPlayer** shows the flower icon, the application version,
copyright and author in a themed dialog laid out like WinSap's.
**Help > Help Topics** (F1) opens a scrollable guide to the panels, playing modes,
formats, lyrics and every shortcut key, in the current light/dark theme.

## Lyrics

For all supported audio formats, WPlayer first looks for a same-named `.lrc` file beside the audio
file (for example, `song.mp3` and `song.lrc`). For MP3 and WMA, otherwise it reads embedded lyrics
exposed by the Windows `System.Music.Lyrics` property handler, including MP3 USLT
and WMA WM/Lyrics tags. Displaying lyrics does not modify audio or lyrics files.

UTF-8 and BOM-marked UTF-16 sidecars are supported. Timed LRC lyrics show the current
line in bold accent-colored text without a background highlight or a heading.
Scrolling keeps it near the middle of the lyric viewport where possible, including
after resizing and seeking. One finger moves the lyrics on a touch screen; they follow
the song again about four seconds after they stop moving. Repeated timestamps
and the global millisecond offset are supported. Plain lyrics remain manually
scrollable. Lyrics for a different selected file do not follow the playing song's
clock. Loading runs asynchronously, and missing lyrics leave no empty pane;
unreadable or malformed lyrics are reported in the status bar until another file is
selected or a few seconds pass.

The status bar normally shows the playback state, such as "Playing", "Paused" or
"Stopped" followed by the file name, or "Ready" when no file is open. Other messages
show for about six seconds before it returns to that state; progress messages such as
"Reading audio information..." stay until the operation finishes.

Lyrics appear beside the four information lines once the info panel has room for
both: 560 device-independent pixels for the information lines and at least 320 for
the lyrics, which is an info panel about 924 DIPs wide (scaled with the display DPI).
A maximized window on a 1920x1080 display at 100-150% scaling qualifies. On wider
panels the two columns split the space evenly. Below that width the lyrics appear
underneath. Minimum height accommodates the stacked
layout while keeping playback controls visible.

## Audio and controls

**Mono and stereo** WAV, MP3, WMA, and headerless RAW/PCM are supported. WAV,
MP3 and WMA use their embedded source sample rate and channel layout. On first
run WPlayer also detects which of **AAC, AIFF, FLAC, M4A (AAC/ALAC), MKA, Ogg/OGA
and Opus** Windows can play: a type is offered when Media Foundation has a
byte-stream handler for it and, for a known codec, an installed audio decoder
(for example the Store's codec extensions or built-in Windows decoders). The
result is saved in `settings.json` (`FormatCapabilities`) and is detected again
after an upgrade or with **Options > Detect Supported Formats**, which lists the
result. The detected list is what Add files, new playlists and drag-and-drop
accept; tracks already in a playlist always load, and a type that is no longer
available simply reports the usual playback error. Raw settings
default to **16,000 Hz, mono, 16-bit little-endian signed PCM** like WinSap.
Use **Options > Settings**, or click the raw-format status readout,
to choose 8,000-192,000 Hz, mono/stereo, and 8/16/24/32-bit integer PCM. Stereo raw
data is interleaved left/right. 8-bit PCM is unsigned; the other depths are signed.
Floating-point raw files are not supported. Raw format settings apply to every
raw file; embedded-format files are unaffected. Changing raw format restarts an
open raw track from the beginning.

The toolbar provides previous/next track, five-second rewind/fast-forward, stop,
play/pause, volume/mute, position seeking and elapsed/total time. Playback modes:

| Mode | Behavior at track end |
| --- | --- |
| One file only | Play the current file once, then stop |
| In order | Next file; stop at the end of the list |
| List loop | Next file; wrap at the end of the list |
| Shuffle | Visit every file once per cycle, then reshuffle |
| Random | Fresh random choice each time; files can repeat before all have played (no immediate repeat when possible) |
| One file loop | Repeat the current file |

Previous/next use listening history in Shuffle and Random modes. Manual next
still moves to another file in either single-file mode. In order remains the
default for existing and new libraries. Browsing other playlists does
not change the active playback queue.

| Shortcut | Action |
| --- | --- |
| Ctrl+N | New playlist |
| Ctrl+O | Add files |
| Space | Play/pause (outside editable controls) |
| Ctrl+Left / Ctrl+Right | Previous/next track |
| Delete | Remove selected rows from playlist |
| Double-click row | Play that file |
| F1 | Help Topics |

Playback uses separate native decoding and rendering workers:

- **RAW and PCM/32-bit-float WAV:** direct file reads and 64-bit seeking, without
  copying or loading the entire audio file. Raw files over 4 GB are supported;
  ordinary RIFF WAV still has its format's 32-bit chunk-size limit.
- **MP3, WMA, compressed WAV and detected formats:** Media Foundation Source Reader decodes
  incrementally using installed Windows codecs.
- **Output:** event-driven, shared-mode WASAPI. The audio endpoint is prepared
  asynchronously at app startup and reused between tracks. Windows' high-quality
  Audio Resampler converts small buffers to the device mix format when necessary.
  Stereo left/right remain separate on stereo output; mono plays through both
  stereo speakers. Output is not exclusive-mode or guaranteed bit-perfect.
- **Scheduling headroom:** disk I/O, decoding and resampling fill a bounded
  one-second PCM queue ahead of playback. The higher-priority render worker only
  copies ready frames into WASAPI, with a requested 200 ms endpoint buffer.
  Startup primes a small part of the queue, not the whole file. Seeking flushes
  queued old audio before decoding at the new position.

If the endpoint still drains, WPlayer reports an underrun in the status bar and
restarts from the next unplayed source frame after rebuffering, without skipping
source samples. Buffering cannot guarantee glitch-free sound when the VM, host,
or audio driver stops servicing audio for longer than the available headroom.

Playback and seeking do not create temporary audio files. Missing decoders,
invalid files and device errors are reported rather than silently skipped.

## Total Commander plugin

`bin\WPlayer_wlx.zip` is WPlayer's file information and play controls as a Lister
plugin (`WPlayer.wlx64`) for 64-bit Total Commander. F3 and Quick View (Ctrl+Q) play
the current audio file; there is no playlist and no Previous or Next button. To
install it, press Enter on the zip in Total Commander and confirm. It carries its
own `tag.dll` and does not need WPlayer to be installed.

| Key | Action |
| --- | --- |
| Space | Play / pause |
| Left / Right | Back / forward 5 seconds |
| Up / Down | Volume |
| M | Mute |

Right-clicking opens a menu with play, stop, seek and mute. At the end the file
rewinds, and Play starts it again. Starting playback in one Lister window pauses the
others. The volume and mute are remembered. With several files selected, Lister's
own N and P keys go through them.

It plays the formats WPlayer plays: MP3, FLAC, WAV, M4A, WMA, AAC, AIFF, OGG, Opus,
MKA and raw PCM, using Windows decoders. A file Windows cannot decode is left to
Lister or another plugin. Raw files use the raw format last chosen in WPlayer; a
camera `.raw` picture would play as noise.

## WinSap integration

Right-click any file and choose **Open in WinSap**. WPlayer looks for WinSap
beside its executable or in a sibling `winsap` project, or prompts for the
executable. Its location can also be set under Options.

**WPlayer sends the original file unchanged.** There is no decoding, downmixing,
resampling, raw-to-WAV wrapping, or analysis copy. WinSap is launched with the
original file's directory as its working directory and its filename as one
process argument. WinSap decides whether it supports the file and handles any
rejection. Raw files use WinSap's own raw-format settings.

Older WinSap command-line parsers may reject filenames containing spaces even
though WPlayer passes them as one argument. WPlayer does not rename or copy files
to work around those parsers. Copies left in `%USERPROFILE%\.wplayer\analysis`
by earlier WPlayer builds are no longer used; they can be removed after closing
any WinSap windows that still have them open.

## Verification

`.\build.ps1 -Test` builds `out\Release` and runs two ctest suites without a
third-party test framework. They use synthetic WAV fixtures and Media Foundation
encoders where available, and need no audio output device:

- **`native_unit_tests`** (`tests\Native\tests.cpp`): JSON round-trips of
  real-format 1.x playlists and `settings.json` (including unknown fields,
  malformed playlists left on disk and atomic saves); raw/PCM format handling and
  WAV parsing; all six playback-order modes with Shuffle/Random history; LRC
  parsing (UTF-8/UTF-16, repeated timestamps, offsets); import and duplicate
  handling; the property-edit transaction with byte-for-byte audio payload
  preservation, preserved unrelated tags, no-overwrite renames, `.lrc` handling,
  playlist-reference updates and rollback after injected failures; online
  matching normalization and confidence rules; LRCLIB and optional NetEase
  response parsing and source priority; drag reordering and the WinSap
  launcher lookup.
- **`engine_tests`** (`src\WPlayer.Native\PlayerTests.cpp`): the streaming
  engine's native tests. They inject a 300 ms decoder stall while consuming audio
  in real time, checking that render-side reads do not block, frames remain
  ordered and unchanged, the queue stays bounded, and EOF, in-flight seeking,
  decoder errors and full-queue shutdown are handled correctly.

The 1.x managed suite in `tests\WPlayer.Tests` drove the WPF UI and is kept only
as a reference; it does not test the native app.
