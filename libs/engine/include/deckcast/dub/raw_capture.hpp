// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Raw captures of the radio signal of a LaserDisc or a tape, for the page Copy › LaserDisc or tape and for the capture
/// command: the facts of a raw capture, and its decode to a set of files that CaptureViewer opens. The decoder is in
/// dc_analog of core.

#include <deckcast/analog/rf_decode.hpp>
#include <deckcast/base/job.hpp>
#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>

#include <filesystem>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace dc::dub {

/// The facts of a raw capture.
struct RawCaptureInfo {
    analog::RfFacts facts;  ///< The system and the tracks that a short test found.
    f64 rate{0.0};          ///< The samples in a second.
    f64 seconds{0.0};       ///< The length, or 0 when the file does not tell it.
    /// Tells if the capture has the signal of a LaserDisc, a VHS tape or an S-VHS tape.
    [[nodiscard]] bool decodable() const noexcept { return facts.system != analog::VideoSystem::other; }
};

/// The settings of decode_raw_capture().
struct RawDecodeSettings {
    std::filesystem::path video;   ///< The .tbc file to write. The other files of the set get the same name.
    f64 rate{0.0};                 ///< The samples in a second, or 0 to use the rate of the file.
    analog::RfDecodeOptions disc;  ///< The settings of the decoder. The function sets the name of the program.
};

/// The result of decode_raw_capture().
struct RawDecodeReport {
    std::filesystem::path video;        ///< The .tbc file.
    std::string summary;                ///< What the set has, for example "NTSC, 500 fields, digital track".
    std::vector<std::string> warnings;  ///< The problems, for example lost fields.
};

/// Tells if a file has the extension of a raw capture. This includes extensions that other files also have, for example
/// .flac, so use it only when the user selected a file as a capture. analog::is_rf_file() is for all other files.
[[nodiscard]] bool is_raw_capture(const std::filesystem::path& file);

/// Opens a raw capture and examines a short part of it.
/// @param file  The file.
/// @param rate  The samples in a second, or 0 to use the rate of the file.
/// It fails with the errors of analog::open_rf_source() and analog::examine_rf(). A capture without the signal of a
/// known signal is not a failure: see RawCaptureInfo::decodable().
[[nodiscard]] Result<RawCaptureInfo> examine_raw_capture(const std::filesystem::path& file, f64 rate = 0.0);

/// Decodes a raw capture to a set of files.
/// @param file      The raw capture.
/// @param settings  The settings.
/// @param control   The progress and the cancel flag.
/// It fails with invalid_argument when the output has no .tbc extension, and with the errors of analog::RfDecode.
[[nodiscard]] Result<RawDecodeReport> decode_raw_capture(const std::filesystem::path& file,
                                                         const RawDecodeSettings& settings,
                                                         const JobControl& control = {});

/// Gives the facts of a raw capture as pairs of a name and a text, for example {"System", "PAL"}.
[[nodiscard]] std::vector<std::pair<std::string, std::string>> describe_raw_capture(const RawCaptureInfo& info);

}  // namespace dc::dub
