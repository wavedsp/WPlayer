# WPlayer

A Windows playlist player for listening tests, with a traditional desktop layout
similar to WinSap. WPF provides the UI; a native C++ streaming engine handles
audio through Windows codecs and WASAPI, with no third-party audio engine.
The bundled TagLibSharp library is used only for metadata reading and editing.

## License

WPlayer's own code is distributed under the **MIT License**, like WinSap.
See `LICENSE`, also included beside the executable in build and published output.

Third-party components retain their own licenses; WPlayer's MIT license does not
relicense them. TagLibSharp 2.3.0 is **LGPL-2.1-only**, supplied as a separate,
unmodified `TagLibSharp.dll`. Its license, attribution and source/package locations
are in `licenses\TagLibSharp-LGPL-2.1.txt` and `licenses\TagLibSharp-NOTICE.txt`.
Keep these notices and observe the LGPL distribution requirements when
redistributing the library. WPlayer uses the separately installed Microsoft .NET
Desktop Runtime under its own license; no .NET runtime files are bundled.

## Run and build

Launch `bin\wplayer.exe`. Copy the **entire `bin` folder** when moving WPlayer
to another computer, not just its EXE and DLL. WPlayer is framework-dependent:
it runs on the shared, machine-wide **x64 .NET 10 Desktop Runtime**, which the
installer adds only when no .NET 10 Desktop Runtime is installed. To run the
portable `bin` folder elsewhere, install that runtime from
https://dotnet.microsoft.com/download/dotnet/10.0 first.
Requires x64 Windows 10/11. Keep `wplayer_native.dll`, `TagLibSharp.dll` and the
`licenses` folder with the executable.
Building requires the .NET 10 SDK
and Visual Studio 2022 or Build Tools with **Desktop development with C++**
(MSVC v143 and a Windows SDK). To edit the WPF UI, use a Visual Studio version
supporting .NET 10 with the .NET desktop development workload. The managed project builds the native
DLL automatically.
Windows N editions need the Windows Media Feature Pack for the native codecs.

The application icon keeps WinSap's red waveform inside a single four-color
ring, with equal green, light-orange, red and blue quarters and gradient lighting.
The editable vector source is
`src\WPlayer\wplayer.svg`. Regenerate the multi-resolution Windows icon after
editing it with
`powershell.exe -STA -NoProfile -File .\tools\generate-icon.ps1`.
The generator uses Windows' built-in WPF renderer; no image editor is required.

```powershell
.\build.ps1                  # Release build
.\build.ps1 -Test -Publish   # Tests and framework-dependent output in bin
.\build.ps1 -Portable        # Compatibility alias for -Publish
```

For focused playback, real mouse seeking and single-instance regressions, run
`dotnet run --project tests\WPlayer.Tests -c Release -- --playback-only`.
On a locked or noninteractive desktop, append `--no-input` to omit physical
mouse gestures explicitly; playback, UI position changes and single-instance
checks still run.

Publishing targets the shared .NET 10 Desktop Runtime; neither the SDK nor the
runtime is copied into `bin`.
WPlayer and its packages are precompiled with ReadyToRun (`PublishReadyToRun`).
WPF does not support Native AOT, and the shared .NET and WPF framework
assemblies are already ReadyToRun images. A self-contained build made the first
launch after a reboot about twice as slow, because antivirus had to scan its
private ~80 MB runtime copy; the shared runtime is scanned and cached once for
all .NET apps. Runtime security updates come from Windows Update or the .NET
installer, not from republishing WPlayer.

Open `WPlayer.sln` in Visual Studio, or run directly:

```powershell
dotnet run --project src\WPlayer\WPlayer.csproj
```

## WaveDSP Audio installer

`artifacts\installer\wavedsp-audio-setup-1.0.0-x64.exe` installs both applications.
The audio bundle contains WinSap 3.0.0 and WPlayer 1.0.0; the `wavedsp-audio`
filename distinguishes it from a future `wavedsp-vista` image/video bundle.
Windows Installed apps lists this bundle as **WaveDsp Audio (WPlayer and WinSap)**,
separately from **WaveDsp WVista**. The existing registration identity is retained
for upgrades.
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

WPlayer needs the **x64 .NET 10 Desktop Runtime**. Setup looks for a machine-wide
.NET 10 Desktop Runtime (through the registered .NET install location, then
`C:\Program Files\dotnet`) and uses it if any 10.0.x version is present.
Otherwise it runs the embedded, Microsoft-signed runtime installer for all
users, which needs administrator permission (a UAC prompt even for **Only me**).
`build-installer.ps1` downloads the latest .NET 10 Desktop Runtime installer
from Microsoft's release metadata, checks its SHA-512 hash and Microsoft
signature, and caches it in `artifacts\installer-tools\dotnet`.
Pass `/NORUNTIME` to skip the runtime step, for example when the runtime is
deployed separately. Uninstall leaves the shared runtime installed for other apps.
WinSap does not require .NET; its Visual C++
runtime DLLs are included app-locally with their redistribution notice.
This build is unsigned, so Windows may show an unknown-publisher warning.

Build from this repository with the .NET SDK and Visual Studio tools described
above; the sibling `..\winsap` repository is required:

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
.\build-installer.ps1 -Version 1.0.1   # Set the installer version
.\build-installer.ps1 -SkipBuild       # Package existing bin and WinSap Release output
```

The script uses an installed NSIS compiler or downloads a SHA-256-verified
portable copy into `artifacts\installer-tools`, without installing system tools.
Setup and a SHA-256 payload manifest are written to `artifacts\installer`.
Use `-WinSapRoot` or `-CompilerPath` to override those inputs.

The default WinSap path is resolved relative to this script, not the current
working directory or an old `C:\projects\winsap` checkout. A normal installer
build publishes this WPlayer source and builds the sibling WinSap solution,
then packages that checkout's `bin\x64\Release\winsap.exe` and icon. Missing
WinSap inputs fail explicitly; the script does not fall back to another copy.
Use the normal build for releases. `-SkipBuild` intentionally reuses existing
published WPlayer and WinSap binaries, which may be stale after source changes.

For silent deployment, use `/S /CURRENTUSER` or run elevated with `/S /ALLUSERS`.
An optional `/D=absolute install path` must be the last argument.
Unelevated silent all-users installation returns
**740**; locked or unwritable existing application files return **1618**; a
missing runtime that could not be installed returns **1603**.
Uninstall through Windows Installed apps, the Start menu, or `Uninstall.exe`.
Uninstall removes packaged files and shortcuts, but preserves user-added files,
playlists, settings and audio files.
In particular, uninstall never removes or modifies `%USERPROFILE%\.wplayer`,
`%USERPROFILE%\.wvista` or `HKCU\Software\WangTian\WinSap`.

Installer verification uses unique per-user registration and shortcut names,
checks that the wizard has no .NET prerequisite page, installs to a path containing
spaces and Unicode, checks payload hashes and shared .NET 10 startup, and
exercises safe uninstall:

```powershell
$package = .\build-installer.ps1 -KeepStaging
.\installer\test-installer.ps1 -Staging $package.Staging -Compiler $package.Compiler
```

Run this interactive-desktop test unelevated. If no machine-wide .NET 10 Desktop
Runtime exists, the test installs with `/NORUNTIME` and launches the apps with
`DOTNET_ROOT` set to a per-user .NET 10 (`%USERPROFILE%\.dotnet`).
It verifies the all-users default and elevation-required failure path without
performing a machine-wide installation. Test artifacts and retained staging are
reported for inspection.

## Source control

Commit source, project files, build/installer scripts, tests, SVG/ICO artwork,
`LICENSE` and third-party notices. The checked-in `.gitignore` excludes `.vs`,
all `bin`/`obj` directories, `artifacts` (including installers and downloaded
tools), and `*.user` settings. Do not force-add these generated files.
NuGet restores TagLibSharp and the .NET packs; the build compiles the native
audio engine. None of their generated DLLs belongs in the source repository.
Distribute built packages separately from source, for example as release assets.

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
TagLibSharp also reading WAV tags that Windows does not expose consistently.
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
re-encoding audio. Audio payloads, embedded artwork, lyrics and unrelated tags
are preserved. Work is prepared on temporary copies beside the originals, with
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

This is an independent C# implementation inspired by LXMusic's normalized-name,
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

Fetched metadata/pictures use the same TagLibSharp transaction as manual edits,
without decoding or re-encoding audio. Sidecar lyrics participate in staging,
backup and rollback together with audio and playlist updates. RAW/PCM can receive
an `.lrc` sidecar and a single-file rename, but has no embedded metadata/artwork.
No provider account, API key, browser cookies or extra player engine is needed.

Provider documentation: `https://lrclib.net/docs`,
`https://musicbrainz.org/doc/MusicBrainz_API`,
`https://musicbrainz.org/doc/Cover_Art_Archive/API`.

## Appearance

Use **Options > Appearance** to select **Blue, Green, Red, Purple or Grey**.
Playback control icons use accent-colored lines on transparent backgrounds.
Playback-position and volume sliders, as well as playlist/file selection, follow
the matching accent. Choose **Light**, **Dark** or **Follow
system**; Follow system also responds to Windows app-theme changes while WPlayer
is open. Save applies the choices immediately and restores them on the next run.
File and playlist popup menus use the same palette throughout, without a separate
light-colored icon gutter behind their labels.
The application and taskbar icon use the WinSap flower logo with its grey
background made transparent, packaged at multiple sizes for Windows DPI scaling.
**Help > About WPlayer** displays the application version (currently **1.0.0**)
and uses the same flower icon in its themed dialog.

## Lyrics

For all supported audio formats, WPlayer first looks for a same-named `.lrc` file beside the audio
file (for example, `song.mp3` and `song.lrc`). For MP3 and WMA, otherwise it reads embedded lyrics
exposed by the Windows `System.Music.Lyrics` property handler, including MP3 USLT
and WMA WM/Lyrics tags. Displaying lyrics does not modify audio or lyrics files.

UTF-8 and BOM-marked UTF-16 sidecars are supported. Timed LRC lyrics show the current
line in bold accent-colored text without a background highlight or a heading.
Scrolling keeps it near the middle of the lyric viewport where possible, including
after resizing and seeking; repeated timestamps
and the global millisecond offset are supported. Plain lyrics remain manually
scrollable. Lyrics for a different selected file do not follow the playing song's
clock. Loading runs asynchronously, and missing lyrics leave no empty pane;
unreadable or malformed lyrics are reported in the status bar.

At an info-panel width of at least twice its minimum width (currently
2 x 680 = 1360 WPF units), lyrics appear beside the four information lines.
Below that width they appear underneath. Minimum height accommodates the stacked
layout while keeping playback controls visible.

## Audio and controls

**Mono and stereo** WAV, MP3, WMA, and headerless RAW/PCM are supported. WAV,
MP3 and WMA use their embedded source sample rate and channel layout. Raw settings
default to **16,000 Hz, mono, 16-bit little-endian signed PCM** like WinSap.
Use Options > Audio and WinSap settings, or click the raw-format status readout,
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

Playback uses separate native decoding and rendering workers:

- **RAW and PCM/32-bit-float WAV:** direct file reads and 64-bit seeking, without
  copying or loading the entire audio file. Raw files over 4 GB are supported;
  ordinary RIFF WAV still has its format's 32-bit chunk-size limit.
- **MP3, WMA and compressed WAV:** Media Foundation Source Reader decodes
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

`dotnet run --project tests\WPlayer.Tests -c Release -- --info-only` checks
information folding, independent lyrics visibility, narrow/wide layouts,
control bounds and restart persistence without requiring audio output.

`.\build.ps1 -Test` runs a standalone Windows desktop test executable without a
third-party test framework. It
generates real stereo PCM, MP3 and WMA fixtures using Windows codecs, exercises
storage, navigation modes, raw formats, stereo data preservation, actual media
playback/pause/seek/stop/completion and unchanged original-file handoff to WinSap, and drives
the actual WPF dialogs and controls through playlist creation, rename, file
addition/removal, audio settings and restart. It also checks for WPF binding
errors, internal drag/drop and multi-selection reordering, persisted playlist/file
order, single/batch property dialogs, cross-playlist file-reference updates,
byte-for-byte audio payload preservation and rollback after file/persistence errors.
It also checks embedded artwork and its alignment, all theme/accent combinations, and
appearance persistence. It drags both panel dividers and checks window/layout
restoration, including maximized/minimized state and off-screen recovery. UI
checks also cover last-played track restoration, the minimum-size Add Files
button, real embedded MP3/WMA lyrics, UTF-8/UTF-16 sidecars, synchronized lyric
scrolling/seeking, cancellation, the exact responsive-layout breakpoint, centered
bold-only current lyrics and transparent multi-size icons, including the icon
exposed to the native taskbar window. UI
captures are written to `artifacts`, including
`smoke-test.png`, `appearance-light.png`, `appearance-dark.png` and
`settings-dark.png`, `lyrics-wide.png` and `lyrics-narrow.png`. Tests use an isolated
temporary library and do not modify your personal playlists.

The streaming regression checks first playback-clock advance within 500 ms
after endpoint preparation for short WAV, one-hour WAV, raw over 4 GB, MP3 and
WMA. It also checks bounded decode-ahead independent of file length, acknowledged
long-file seeks within 250 ms, rapid track changes, corrupt-file errors and
recovery. Large fixtures are sparse, not multi-gigabyte disk allocations.
These thresholds are regression targets on the test machine, not timing
guarantees for every audio driver or a heavily loaded system.

Native tests inject a 300 ms decoder stall while consuming audio in real time,
checking that the render-side reads do not block, frames remain ordered and
unchanged, the queue stays bounded, and EOF, in-flight seeking, decoder errors
and full-queue shutdown are handled correctly.

On machines without an audio output device, run
`dotnet run --project tests\WPlayer.Tests\WPlayer.Tests.csproj -c Release -- --ui-only`
for storage, audio-preserving metadata edits, rollback, drag/drop ordering, layout,
About-dialog and track-selection/lyrics UI checks.
This explicitly skips live playback, playback-navigation integration checks and
desktop captures. It is not a replacement for the full suite in an active
Windows desktop session with working audio.
