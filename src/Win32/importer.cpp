/************************************************************************
 *
 *  WPlayer - Track Import
 *
 *  FILE:      importer.cpp
 *
 *  PURPOSE:   See importer.h. The property store gives the same values
 *             1.x read through Shell.Application's ExtendedProperty, but
 *             without starting the shell automation server per import.
 *
 *  Update:    2026.11 Native Win32 port (2.0.0)
 *
 ************************************************************************/

#include "importer.h"
#include "tags.h"

#include <shobjidl.h>
#include <propkey.h>
#include <propvarutil.h>

#include <cmath>
#include <unordered_set>

namespace wplayer {

// ===================== PCM and WAV headers =======================

namespace {

uint32_t ReadU32(const unsigned char* p) { return p[0] | (p[1] << 8) | (p[2] << 16) | (static_cast<uint32_t>(p[3]) << 24); }
uint16_t ReadU16(const unsigned char* p) { return static_cast<uint16_t>(p[0] | (p[1] << 8)); }

[[noreturn]] void Invalid(const wchar_t* message)
{
  throw AppError(message, AppError::Kind::InvalidData);
}

void ReadExact(HANDLE file, void* buffer, DWORD size, const std::wstring& path)
{
  DWORD read = 0;
  const BOOL ok = ReadFile(file, buffer, size, &read, nullptr);
  if (!ok) ThrowFileError(GetLastError(), path);
  if (read != size) Invalid(L"The WAV file is truncated.");
}

} // namespace

/*****************************************************************************
 * PcmWave::ReadMetadata
 *
 * WAV durations add up every data chunk and divide by the byte rate, which
 * is what the engine plays; chunk walking stops quietly at a trailing
 * partial header, as the 1.x reader did.
 *
 *****************************************************************************/
void PcmWave::ReadMetadata(Track& track, const PlayerSettings& settings)
{
  const uint64_t length = FileSize(track.filePath);
  track.size = static_cast<long long>(length);
  if (track.IsRaw()) {
    const int align = settings.rawChannels * settings.rawBitsPerSample / 8;
    if (length == 0 || align <= 0 || length % static_cast<uint64_t>(align) != 0) {
      Invalid(L"Raw PCM data does not contain complete sample frames.");
    }
    track.sampleRate = settings.rawSampleRate;
    track.channels = settings.rawChannels;
    track.bitsPerSample = settings.rawBitsPerSample;
    track.durationSeconds = static_cast<double>(length) / (static_cast<double>(settings.rawSampleRate) * align);
    return;
  }
  if (!EqualsIgnoreCase(Extension(track.filePath), L".wav")) return;
  UniqueHandle file(CreateFileW(track.filePath.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr));
  if (file.get() == INVALID_HANDLE_VALUE) {
    const DWORD error = GetLastError();
    file.release();
    ThrowFileError(error, track.filePath);
  }
  unsigned char header[12];
  if (length < 12) Invalid(L"Not a RIFF WAV file.");
  ReadExact(file.get(), header, 12, track.filePath);
  if (ReadU32(header) != 0x46464952) Invalid(L"Not a RIFF WAV file.");
  if (ReadU32(header + 8) != 0x45564157) Invalid(L"Not a WAVE file.");
  uint32_t byteRate = 0;
  uint64_t dataLength = 0;
  uint64_t position = 12;
  while (position + 8 <= length) {
    unsigned char chunk[8];
    ReadExact(file.get(), chunk, 8, track.filePath);
    const uint32_t id = ReadU32(chunk);
    const uint32_t size = ReadU32(chunk + 4);
    const uint64_t end = position + 8 + size;
    if (end > length) Invalid(L"The WAV file is truncated.");
    if (id == 0x20746d66 && size >= 16) {
      unsigned char format[16];
      ReadExact(file.get(), format, 16, track.filePath);
      track.channels = ReadU16(format + 2);
      const uint32_t rate = ReadU32(format + 4);
      if (rate > static_cast<uint32_t>(INT_MAX)) Invalid(L"Arithmetic operation resulted in an overflow.");
      track.sampleRate = static_cast<int>(rate);
      byteRate = ReadU32(format + 8);
      track.bitsPerSample = ReadU16(format + 14);
    } else if (id == 0x61746164) {
      dataLength += size;
    }
    position = std::min(end + (size & 1), length);
    LARGE_INTEGER to{};
    to.QuadPart = static_cast<LONGLONG>(position);
    SetFilePointerEx(file.get(), to, nullptr, FILE_BEGIN);
  }
  if (byteRate > 0) track.durationSeconds = static_cast<double>(dataLength) / byteRate;
}

// ===================== Property system =======================

namespace {

std::wstring Text(const PROPVARIANT& value)
{
  if (value.vt == VT_LPWSTR && value.pwszVal) return value.pwszVal;
  if (value.vt == (VT_VECTOR | VT_LPWSTR)) {
    std::wstring joined;
    for (ULONG i = 0; i < value.calpwstr.cElems; ++i) {
      if (i > 0) joined += L"; ";
      if (value.calpwstr.pElems[i]) joined += value.calpwstr.pElems[i];
    }
    return joined;
  }
  return L"";
}

double Number(const PROPVARIANT& value)
{
  double number = 0;
  const HRESULT hr = PropVariantToDouble(value, &number);
  return SUCCEEDED(hr) && std::isfinite(number) ? number : 0;
}

int Checked(double value)
{
  if (value > INT_MAX) throw AppError(L"Arithmetic operation resulted in an overflow.");
  return static_cast<int>(value);
}

} // namespace

void TrackImporter::ReadShellMetadata(Track& track)
{
  IPropertyStore* store = nullptr;
  const HRESULT opened = SHGetPropertyStoreFromParsingName(track.filePath.c_str(), nullptr, GPS_BESTEFFORT, IID_PPV_ARGS(&store));
  if (FAILED(opened)) throw AppError(Trim(SystemMessage(static_cast<DWORD>(opened))));
  struct Release {
    IPropertyStore* store;
    ~Release() { store->Release(); }
  } release{ store };
  auto read = [&](const PROPERTYKEY& key) {
    PROPVARIANT value;
    PropVariantInit(&value);
    store->GetValue(key, &value);
    return value;
  };
  PROPVARIANT title = read(PKEY_Title), artist = read(PKEY_Music_Artist), album = read(PKEY_Music_AlbumTitle);
  PROPVARIANT duration = read(PKEY_Media_Duration), rate = read(PKEY_Audio_SampleRate);
  PROPVARIANT channels = read(PKEY_Audio_ChannelCount), bits = read(PKEY_Audio_SampleSize);
  track.title = Text(title);
  track.artist = Text(artist);
  track.album = Text(album);
  const double durationValue = Number(duration);
  if (durationValue > 0) track.durationSeconds = durationValue / 10000000;
  const double rateValue = Number(rate), channelValue = Number(channels), bitValue = Number(bits);
  for (PROPVARIANT* value : { &title, &artist, &album, &duration, &rate, &channels, &bits }) PropVariantClear(value);
  if (rateValue > 0) track.sampleRate = Checked(rateValue);
  if (channelValue > 0) track.channels = Checked(channelValue);
  if (bitValue > 0) track.bitsPerSample = Checked(bitValue);
}

// ===================== Import =======================

/*****************************************************************************
 * TrackImporter::Import
 *
 * Unreadable tags leave the track importable with its Issue set; a file
 * that cannot be read at all, or has the wrong extension, becomes a
 * warning instead of a track. The order of the input is kept.
 *
 *****************************************************************************/
ImportResult TrackImporter::Import(const std::vector<std::wstring>& paths, const std::vector<std::wstring>& existing,
  const PlayerSettings& settings, const CancelToken& cancel)
{
  ImportResult result;
  std::unordered_set<std::wstring> known;
  for (const auto& path : existing) known.insert(ToUpperInvariant(path));
  for (const auto& path : paths) {
    ThrowIfCancelled(cancel);
    try {
      const std::wstring fullPath = FullPath(path);
      if (!AudioFiles::IsSupported(fullPath)) {
        result.warnings.push_back(FileName(path) + L": unsupported file type.");
        continue;
      }
      const bool added = known.insert(ToUpperInvariant(fullPath)).second;
      if (!added) continue;
      if (!FileExists(fullPath)) {
        result.warnings.push_back(path + L": file not found.");
        continue;
      }
      auto track = std::make_shared<Track>();
      track->filePath = fullPath;
      PcmWave::ReadMetadata(*track, settings);
      if (!track->IsRaw()) {
        try {
          ReadShellMetadata(*track);
          // The shell property handlers do not read WAV or ADTS AAC tags; TagLib does.
          if (track->Format() == L"WAV" || track->Format() == L"AAC") {
            const Tags::BasicTags wave = Tags::Read(track->filePath);
            if (!wave.title.empty()) track->title = wave.title;
            if (!wave.performers.empty()) {
              std::wstring joined;
              for (size_t i = 0; i < wave.performers.size(); ++i) joined += (i ? L"; " : L"") + wave.performers[i];
              track->artist = joined;
            }
            if (!wave.album.empty()) track->album = wave.album;
          }
        } catch (const AppError& error) {
          track->issue = L"Some metadata could not be read: " + error.Message();
          result.warnings.push_back(track->FileName() + L": " + track->issue);
        }
      }
      result.tracks.push_back(std::move(track));
    } catch (const AppError& error) {
      result.warnings.push_back(FileName(path) + L": " + error.Message());
    }
  }
  return result;
}

} // namespace wplayer
