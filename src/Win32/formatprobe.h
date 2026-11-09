/************************************************************************
 *
 *  WPlayer - Format Probe
 *
 *  FILE:      formatprobe.h
 *
 *  PURPOSE:   Detects which audio file types this machine can play. The
 *             baseline (RAW/PCM and WAV, which the engine reads itself,
 *             and MP3/WMA, whose decoders ship with Windows) is always
 *             supported; each probe candidate needs a Media Foundation
 *             byte-stream handler and, where its audio subtype is known,
 *             an installed decoder. The result is saved in settings.json
 *             and probed again only after an upgrade or on request.
 *
 *  Update:    2026.11 First-run format capability detection (2.0.0)
 *
 ************************************************************************/

#pragma once

#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace wplayer {

// settings.json "FormatCapabilities": the probe result and what produced it.
struct FormatCapabilities {
  int probeVersion = 0;
  std::wstring appVersion;
  std::vector<std::wstring> audioExtensions;
};

namespace FormatProbe {

// Bump when the candidates or the detection rules change, so saved results are probed again.
inline constexpr int Version = 1;

// Normalised (lower case, leading dot, sorted) and fixed at build time.
const std::vector<std::wstring>& Baseline();
const std::vector<std::wstring>& Candidates();

// Lower case with a leading dot, without duplicates or malformed entries, sorted.
std::vector<std::wstring> Normalize(const std::vector<std::wstring>& extensions);
// The baseline plus every listed extension that is a probe candidate.
std::vector<std::wstring> Merge(const std::vector<std::wstring>& detected);

// True when the saved result is missing, from another probe version or from another app version.
bool NeedsProbe(const std::optional<FormatCapabilities>& saved, std::wstring_view appVersion);
bool NeedsProbe(const std::optional<FormatCapabilities>& saved);

// Never throws and is never empty; the baseline when Media Foundation cannot be queried.
std::vector<std::wstring> DetectAudio();
// DetectAudio stamped with the probe and app versions.
FormatCapabilities Detect();

// The list to gate on: the saved one when still current, otherwise a fresh
// probe, which replaces `saved`. Returns true when it probed.
bool Resolve(std::optional<FormatCapabilities>& saved);

} // namespace FormatProbe
} // namespace wplayer
