// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#pragma once

/// @file
/// Disc presets: one class for each kind of folder that Create › Folder knows (DVD-Video, DVD-Audio, Blu-ray, a CD
/// image, audio, video and other data). A preset tells if a folder fits it, adds its checks, offers and notes to the
/// scan, and gives the file systems and the label of the image. scan_folder() tries the presets of disc_presets() in
/// order. To add a kind of disc (for example an MP3 disc), add a FolderKind and a DiscPreset subclass, and put the
/// preset in the list. Do not add a switch statement on FolderKind.

#include <deckcast/base/types.hpp>
#include <deckcast/dub/data_build.hpp>
#include <deckcast/dub/folder_scan.hpp>

#include <filesystem>
#include <map>
#include <span>
#include <string>

namespace dc::dub {

/// The facts of a folder that the presets use, in addition to the counts of FolderScan.
struct FolderFacts {
    std::map<std::string, std::filesystem::path> top;  ///< The entries at the top of the folder, by upper-case name.
    usize data_files{0};  ///< The files that are not audio, video, CUE sheets, BIN or IMG files, or side files.

    /// Tells if the top of the folder has a folder with this upper-case name.
    [[nodiscard]] bool has_folder(const std::string& name) const;
};

/// The base class of a disc preset.
class DiscPreset {
public:
    DiscPreset(const DiscPreset&) = delete;
    DiscPreset& operator=(const DiscPreset&) = delete;
    DiscPreset(DiscPreset&&) = delete;
    DiscPreset& operator=(DiscPreset&&) = delete;
    /// Destroys the preset.
    virtual ~DiscPreset() = default;

    /// Gives the kind of folder of the preset.
    [[nodiscard]] virtual FolderKind kind() const noexcept = 0;
    /// Gives the name of the kind for people, for example "DVD-Video".
    [[nodiscard]] virtual const char* name() const noexcept = 0;
    /// Tells if the folder fits the preset. The scan has the counts of the files.
    [[nodiscard]] virtual bool matches(const FolderScan& scan, const FolderFacts& facts) const = 0;
    /// Adds the checks, the offers (the best first) and the notes of the preset to the scan.
    virtual void examine(FolderScan& scan, const FolderFacts& facts) const = 0;
    /// Gives the build settings of an image of the folder. The default is ISO 9660, Joliet and UDF 1.02, with the
    /// folder name as the label.
    [[nodiscard]] virtual DataBuildSettings build_settings(const FolderScan& scan) const;

protected:
    /// Makes the preset.
    DiscPreset() = default;
};

/// Gives the presets in the order that scan_folder() tries them. The last preset (data) fits each folder.
[[nodiscard]] std::span<const DiscPreset* const> disc_presets();

/// Gives the preset of a kind of folder.
[[nodiscard]] const DiscPreset& disc_preset(FolderKind kind) noexcept;

}  // namespace dc::dub
