// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The disc image of a DVD-Video folder (roadmap milestone 7, step 7). make_dvd_image() writes an ISO 9660 and UDF
/// 1.02 bridge image, as the mechanics sheet of the dub-re-dvda reference design gives it: the files of VIDEO_TS one
/// after the other in DVD order (VIDEO_TS.IFO, VIDEO_TS.VOB, VIDEO_TS.BUP, then for each title set its IFO, its menu
/// VOB, its title VOBs and its BUP), from the start of an ECC block (16 sectors), and an empty AUDIO_TS folder. A disc
/// that does not fit on one layer gets a layer break from core (choose_layer_break()): the first sector of a VOBU of a
/// title, on an ECC block, with layer 0 the larger layer. The burn of the image uses the data burn of the engine;
/// dvd_video_layer_break() gives the same break back from an image, so the burn can set it.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/dvd/project.hpp>
#include <deckcast/fs/volume.hpp>

#include <atomic>
#include <filesystem>
#include <functional>
#include <string>
#include <vector>

namespace dc::dub {

/// The settings of a DVD-Video image.
struct DvdImageOptions {
    std::string label;                        ///< The volume label (see dvd_volume_label()).
    dvd::DiscSize disc{dvd::DiscSize::dvd5};  ///< The largest disc: DVD-5 (one layer) or DVD-9 (two layers).
};

/// The result of a DVD-Video image.
struct DvdImageReport {
    std::filesystem::path image;               ///< The image file (empty for a plan).
    std::vector<std::filesystem::path> files;  ///< The files of VIDEO_TS in disc order.
    u64 sectors{0};                            ///< The sectors of the image.
    u64 layer_break{0};                        ///< The sectors on layer 0 of a two-layer disc, or 0 for one layer.
    bool cell_start{false};                    ///< The layer break is at the start of a cell.
    u32 padding{0};  ///< The empty sectors before the first file that put the break on an ECC block.
};

/// Gives the files of a VIDEO_TS folder in disc order. Fails when the folder has no VIDEO_TS.IFO.
[[nodiscard]] Result<std::vector<std::filesystem::path>> dvd_video_files(const std::filesystem::path& video_ts);

/// Gives a volume label for a DVD-Video disc from a name: capital letters, digits and "_", at most 32 characters.
/// An empty result becomes "DVD_VIDEO".
[[nodiscard]] std::string dvd_volume_label(const std::string& name);

/// Places the image of a folder that holds VIDEO_TS (and AUDIO_TS), and chooses the layer break, but writes nothing.
/// Fails when the files do not fit on the disc, or when a two-layer disc has no VOBU for the break.
[[nodiscard]] Result<DvdImageReport> plan_dvd_image(const std::filesystem::path& folder,
                                                    const DvdImageOptions& options);

/// Writes the image of a folder that holds VIDEO_TS into a file. progress gets the part done (0 to 1). cancel stops it
/// with ErrorCode::conflict.
[[nodiscard]] Result<DvdImageReport> make_dvd_image(const std::filesystem::path& folder,
                                                    const std::filesystem::path& image, const DvdImageOptions& options,
                                                    const std::function<void(f64)>& progress = {},
                                                    const std::atomic<bool>* cancel = nullptr);

/// Gives the layer break of a DVD-Video volume (an image that make_dvd_image() wrote, or another one): the best VOBU
/// start of a title on an ECC block in the second half of the sectors. Gives 0 when the volume has no VIDEO_TS or
/// fits on one layer, or when no VOBU is on an ECC block.
[[nodiscard]] u64 dvd_video_layer_break(fs::Volume& volume, u64 sectors);

}  // namespace dc::dub
