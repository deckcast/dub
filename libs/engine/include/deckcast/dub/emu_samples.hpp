// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Saves the samples of E-mu sampler files as WAV files: an E4 bank (.E4B), an Emulator X bank (.exb) with its
/// "SamplePool" folder, or an Emulator X sample file (.ebl). Core (deckcast/formats/emu_bank.hpp) reads the files.
/// Each WAV file is 16-bit PCM with the rate and the channels of the sample. A sample with a loop also gets a "smpl"
/// chunk with the loop, so that samplers and editors loop it.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>

#include <filesystem>
#include <string>
#include <vector>

namespace dc::dub {

/// The result of save_emu_samples().
struct EmuSampleReport {
    std::vector<std::filesystem::path> written;  ///< The WAV files, in the order of the bank.
    std::vector<std::string> missing;            ///< The sample links of an Emulator X bank whose file is not there.
};

/// Gives the sample file of a sample link of an Emulator X bank: "SamplePool/<bank name>SL<number, 3 digits>.ebl"
/// next to the bank file.
[[nodiscard]] std::filesystem::path emulator_x_sample_file(const std::filesystem::path& bank, u32 number);

/// Writes each sample of an E-mu file as a WAV file in the folder: "<number, 3 digits> <name>.wav". The folder is
/// made when it is not there. It fails with parse for a file that is not an E4 or Emulator X file, with conflict when
/// a WAV file is there already and overwrite is false, and with io when a file cannot be read or written. A missing
/// sample file of an Emulator X bank is not an error: the report names it.
[[nodiscard]] Result<EmuSampleReport> save_emu_samples(const std::filesystem::path& file,
                                                       const std::filesystem::path& folder, bool overwrite = false);

/// Adds a "smpl" chunk with one forward loop (frames from loop_start to loop_end, both in the loop) to a WAV file in
/// memory, and corrects the size of the RIFF chunk. The unity note is 60 (middle C).
void add_wav_loop(std::vector<u8>& wav, u32 sample_rate, u32 loop_start, u32 loop_end);

}  // namespace dc::dub
