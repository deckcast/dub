// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
//
// DSD files (DSF and DSDIFF, plain DSD or DST) as PCM input for Dub, through the DSD to PCM
// converter of core. The converter has no delay, so a track starts and ends at the same instant
// as the DSD file.
#pragma once

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/formats/pcm.hpp>

#include <atomic>
#include <filesystem>
#include <string>
#include <utility>
#include <vector>

namespace dc::dub {

/// Tells if a file name has a DSD extension: .dsf, .dff or .dsdiff (any letter case).
[[nodiscard]] bool is_dsd_file(const std::filesystem::path& file);

/// A DSD file converted to PCM.
struct DsdPcm {
    formats::PcmAudio audio;                                ///< Stereo float PCM at the asked rate.
    std::vector<std::pair<std::string, std::string>> tags;  ///< The tags of the file.
    u32 dsd_rate{0};                                        ///< The DSD rate of the file, for example 2822400.
    bool dst{false};                                        ///< True when the file has DST frames.
    u32 bad_frames{0};                                      ///< DST frames that did not decode: DSD silence.
};

/// Reads a DSF or DSDIFF file and converts it to stereo float PCM at pcm_rate (1, 2, 4 or 8
/// times 44100 or 48000, in the family of the DSD rate). A DSDIFF file with DST is decoded with
/// the DST decoder of core. A mono file gives the same signal on both channels. The tags come
/// from the ID3 tag of a DSF file (through the decoder of core) or from the title and artist of
/// a DSDIFF file. It fails with unsupported for more than two channels, with parse for a file
/// that is not DSD, and with conflict when cancel becomes true.
[[nodiscard]] Result<DsdPcm> read_dsd_as_pcm(const std::filesystem::path& file, u32 pcm_rate,
                                             const std::atomic<bool>* cancel = nullptr);

}  // namespace dc::dub
