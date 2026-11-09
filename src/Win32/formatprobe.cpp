/************************************************************************
 *
 *  WPlayer - Format Probe
 *
 *  FILE:      formatprobe.cpp
 *
 *  PURPOSE:   See formatprobe.h. Every candidate goes through the same
 *             paths as MP3 and WMA once it is accepted: Media Foundation's
 *             source reader for playback (Player.cpp), the shell property
 *             system for duration and audio properties, and TagLib for
 *             artwork and tag editing. Candidates are limited to types
 *             TagLib 2.3 opens by extension and that normally hold mono or
 *             stereo audio, which is all the engine plays; AC-3, E-AC-3
 *             and AMR are left out for that reason.
 *
 *  Update:    2026.11 First-run format capability detection (2.0.0)
 *
 ************************************************************************/

#include "formatprobe.h"

#include "util.h"
#include "version.h"

#include <mfapi.h>
#include <mferror.h>
#include <mftransform.h>
#include <objbase.h>

#include <algorithm>
#include <array>
#include <cwctype>

namespace wplayer::FormatProbe {

namespace {

struct Candidate {
  const wchar_t* extension;
  // Any one of these decoders is enough; none listed means the handler is the only check.
  std::array<const GUID*, 3> subtypes;
};

const Candidate Probed[] = {
  { L".aac", { &MFAudioFormat_AAC } },
  { L".aif", {} },
  { L".aiff", {} },
  { L".flac", { &MFAudioFormat_FLAC } },
  { L".m4a", { &MFAudioFormat_AAC, &MFAudioFormat_ALAC } },
  { L".mka", {} },
  { L".oga", { &MFAudioFormat_Vorbis, &MFAudioFormat_FLAC, &MFAudioFormat_Opus } },
  { L".ogg", { &MFAudioFormat_Vorbis } },
  { L".opus", { &MFAudioFormat_Opus } },
};

bool HasByteStreamHandler(const wchar_t* extension)
{
  const std::wstring key = std::wstring(L"SOFTWARE\\Microsoft\\Windows Media Foundation\\ByteStreamHandlers\\") + extension;
  HKEY handle = nullptr;
  const LSTATUS opened = RegOpenKeyExW(HKEY_LOCAL_MACHINE, key.c_str(), 0, KEY_READ | KEY_WOW64_64KEY, &handle);
  if (opened != ERROR_SUCCESS) return false;
  RegCloseKey(handle);
  return true;
}

bool HasDecoder(const GUID& subtype)
{
  MFT_REGISTER_TYPE_INFO input{ MFMediaType_Audio, subtype };
  IMFActivate** activates = nullptr;
  UINT32 count = 0;
  const UINT32 flags = MFT_ENUM_FLAG_SYNCMFT | MFT_ENUM_FLAG_ASYNCMFT | MFT_ENUM_FLAG_LOCALMFT | MFT_ENUM_FLAG_SORTANDFILTER;
  const HRESULT hr = MFTEnumEx(MFT_CATEGORY_AUDIO_DECODER, flags, &input, nullptr, &activates, &count);
  for (UINT32 i = 0; i < count; ++i) {
    if (activates[i]) activates[i]->Release();
  }
  CoTaskMemFree(activates);
  return SUCCEEDED(hr) && count > 0;
}

bool Playable(const Candidate& candidate)
{
  if (!HasByteStreamHandler(candidate.extension)) return false;
  bool mapped = false;
  for (const GUID* subtype : candidate.subtypes) {
    if (!subtype) continue;
    mapped = true;
    if (HasDecoder(*subtype)) return true;
  }
  return !mapped;
}

bool ValidExtension(std::wstring_view text)
{
  if (text.size() < 2 || text.size() > 16 || text[0] != L'.') return false;
  return std::all_of(text.begin() + 1, text.end(), [](wchar_t c) { return c < 0x80 && std::iswalnum(c); });
}

} // namespace

const std::vector<std::wstring>& Baseline()
{
  static const std::vector<std::wstring> list = Normalize({ L".raw", L".pcm", L".wav", L".mp3", L".wma" });
  return list;
}

const std::vector<std::wstring>& Candidates()
{
  static const std::vector<std::wstring> list = [] {
    std::vector<std::wstring> extensions;
    for (const Candidate& candidate : Probed) extensions.push_back(candidate.extension);
    return Normalize(extensions);
  }();
  return list;
}

std::vector<std::wstring> Normalize(const std::vector<std::wstring>& extensions)
{
  std::vector<std::wstring> result;
  for (const std::wstring& entry : extensions) {
    std::wstring extension = ToLowerInvariant(Trim(entry));
    if (!extension.empty() && extension[0] != L'.') extension.insert(0, 1, L'.');
    if (ValidExtension(extension)) result.push_back(std::move(extension));
  }
  std::sort(result.begin(), result.end());
  result.erase(std::unique(result.begin(), result.end()), result.end());
  return result;
}

std::vector<std::wstring> Merge(const std::vector<std::wstring>& detected)
{
  const std::vector<std::wstring>& candidates = Candidates();
  std::vector<std::wstring> merged = Baseline();
  for (const std::wstring& extension : Normalize(detected)) {
    if (std::binary_search(candidates.begin(), candidates.end(), extension)) merged.push_back(extension);
  }
  return Normalize(merged);
}

bool NeedsProbe(const std::optional<FormatCapabilities>& saved, std::wstring_view appVersion)
{
  return !saved || saved->probeVersion != Version || saved->appVersion != appVersion;
}

bool NeedsProbe(const std::optional<FormatCapabilities>& saved)
{
  return NeedsProbe(saved, WPLAYER_VERSION_WSTRING);
}

/*****************************************************************************
 * DetectAudio
 *
 * Only the registry and the MFT catalogue are read, so no file is opened
 * and the probe takes milliseconds. COM is joined if the thread has not
 * done so already; a thread that is already in an apartment keeps it.
 *
 *****************************************************************************/
std::vector<std::wstring> DetectAudio()
{
  std::vector<std::wstring> detected;
  try {
    const HRESULT com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    const HRESULT started = MFStartup(MF_VERSION, MFSTARTUP_LITE);
    if (SUCCEEDED(started)) {
      try {
        for (const Candidate& candidate : Probed) {
          if (Playable(candidate)) detected.push_back(candidate.extension);
        }
      } catch (...) {
        detected.clear();
      }
      MFShutdown();
    }
    if (SUCCEEDED(com)) CoUninitialize();
  } catch (...) {
    detected.clear();
  }
  return Merge(detected);
}

FormatCapabilities Detect()
{
  FormatCapabilities capabilities;
  capabilities.probeVersion = Version;
  capabilities.appVersion = WPLAYER_VERSION_WSTRING;
  capabilities.audioExtensions = DetectAudio();
  return capabilities;
}

bool Resolve(std::optional<FormatCapabilities>& saved)
{
  if (!NeedsProbe(saved)) return false;
  saved = Detect();
  return true;
}

} // namespace wplayer::FormatProbe
