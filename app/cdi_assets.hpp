// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#pragma once

/// @file
/// The pictures and the audio of a CD-i project, read from files next to the project file.

#include <deckcast/dub/cdi_compile.hpp>

#include <filesystem>
#include <string>

namespace dc::dub::app {

/// Reads the files of a CD-i project. A relative path is relative to the folder of the project file.
/// Pictures can be PNG or JPEG. Audio can be any file that the media decoder reads.
class FileCdiAssets final : public CdiAssetSource {
public:
    /// Makes a source for the files in a folder.
    explicit FileCdiAssets(std::filesystem::path folder) : folder_(std::move(folder)) {}

    /// Reads and decodes a picture.
    Result<CdiSourcePicture> picture(const std::string& path) override;

    /// Decodes an audio file at a sample rate and a channel count.
    Result<formats::PcmAudio> audio(const std::string& path, u32 sample_rate, u16 channels) override;

    /// Gives the full path of a file of the project.
    [[nodiscard]] std::filesystem::path resolve(const std::string& path) const;

private:
    std::filesystem::path folder_;
};

}  // namespace dc::dub::app
