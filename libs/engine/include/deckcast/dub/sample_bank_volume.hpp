// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Shows a sample bank of core (formats::SampleBank: an E-mu bank, an SP-12 disk or another sampler format) as a
/// volume with one folder of WAV files, so that the image browser, Explore, the preview and the extract work on
/// sampler disks as on other file systems. Each sample is the file "<number, 3 digits> <name>.wav": 16-bit PCM with
/// the rate and the channels of the sample, and a "smpl" chunk when the sample has a loop. The values are as stored.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/formats/sample_bank.hpp>
#include <deckcast/fs/volume.hpp>

#include <memory>
#include <string>
#include <vector>

namespace dc::dub {

/// Gives the file name of a sample: "<number, 3 digits> <name>.wav", with the characters that file systems refuse
/// changed. An empty name gives "Sample".
[[nodiscard]] std::string sample_file_name(u32 number, const std::string& name);

/// Encodes a sample as a 16-bit WAV file in memory, with a "smpl" chunk when info has a loop.
[[nodiscard]] Result<std::vector<u8>> sample_wav_bytes(const formats::PcmAudio& audio, const formats::SampleInfo& info);

/// A sample bank as a volume: the root folder holds one WAV file for each sample.
class SampleBankVolume final : public fs::Volume {
public:
    /// Shows the bank. The volume owns the bank.
    explicit SampleBankVolume(std::unique_ptr<formats::SampleBank> bank);

    /// Gives the WAV files of the root folder. Another folder gives invalid_argument.
    [[nodiscard]] Result<std::vector<fs::Entry>> list(const fs::Entry& folder) override;
    /// Reads bytes of a WAV file. The volume encodes the file when it is read first and keeps the last one.
    [[nodiscard]] Result<usize> read(const fs::Entry& file, u64 offset, std::span<u8> out) override;

    /// Gives the bank.
    [[nodiscard]] const formats::SampleBank& bank() const noexcept { return *bank_; }

private:
    std::unique_ptr<formats::SampleBank> bank_;  ///< The bank.
    std::vector<fs::Entry> files_;               ///< One WAV file for each sample; id is the sample index + 1.
    u64 cached_id_{0};                           ///< The id of the WAV file in cache_, or 0.
    std::vector<u8> cache_;                      ///< The bytes of the last WAV file that was read.
};

}  // namespace dc::dub
