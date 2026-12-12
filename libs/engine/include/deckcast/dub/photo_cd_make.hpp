// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// A new Photo CD from a folder of pictures. Dub encodes each picture as an Image Pac with
/// dc::fs::make_image_pac() and writes a single-session BIN/CUE disc image with
/// dc::fs::write_photo_cd_disc() in core. Photo CD readers and players read the disc. Run the
/// make on a worker thread.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/fs/photo_cd.hpp>

#include <atomic>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace dc::dub {

/// The largest disc image: 80 minutes of sectors.
inline constexpr u64 kPhotoCdMaxSectors = 80ULL * 60 * 75;

/// Tells if a file is a picture that a new Photo CD can take, from its extension: JPEG, PNG, BMP,
/// GIF, TGA, or an Image Pac (PCD), without regard to case.
[[nodiscard]] bool is_photo_cd_source(const std::filesystem::path& file);

/// Gives the pictures of a folder (not of its subfolders) that is_photo_cd_source() takes, sorted
/// by file name. It fails with not_found when the folder does not open.
[[nodiscard]] Result<std::vector<std::filesystem::path>> list_photo_cd_sources(const std::filesystem::path& folder);

/// Reads a JPEG, PNG, BMP, GIF (first frame) or TGA file as RGB. Transparent pixels are put on
/// black. It fails with not_found or io when the file does not read, and with parse when the data
/// does not decode.
[[nodiscard]] Result<fs::PcdRgb> read_picture_file(const std::filesystem::path& file);

/// The settings of a new Photo CD.
struct PhotoCdMakeSettings {
    std::vector<std::filesystem::path> pictures;     ///< The pictures, in disc order.
    std::filesystem::path output;                    ///< The BIN file. The CUE sheet gets the same name.
    fs::PcdLevel level{fs::PcdLevel::sixteen_base};  ///< The highest level: Base, 4Base or 16Base.
    fs::PcdColor color{fs::PcdColor::kodak};         ///< The colour conversion to PhotoYCC.
    std::string serial;                              ///< The disc serial (12 characters). Empty makes one
                                                     ///< from the time.
    std::optional<s64> created;                      ///< The time of the disc, in seconds from 1970-01-01
                                                     ///< UTC. Nothing uses the clock.
    bool overwrite{false};                           ///< Replace the BIN and CUE files when they exist.
    bool cdi_viewer{true};                           ///< Put the CD-i viewer and the DYUV pictures in the
                                                     ///< CDI folder, so that a CD-i player shows the disc.
    u16 cdi_hold_seconds{8};                         ///< The time of each picture in the CD-i slideshow.
                                                     ///< 0: the next picture comes only with a click.
};

/// The result of a new Photo CD.
struct PhotoCdMakeReport {
    std::filesystem::path bin;  ///< The BIN file.
    std::filesystem::path cue;  ///< The CUE sheet.
    u64 sectors{0};             ///< The number of sectors on the disc.
    int pictures{0};            ///< The number of pictures.
    std::string serial;         ///< The disc serial in INFO.PCD.
    bool cdi_viewer{false};     ///< True when the disc has the CD-i viewer.
};

/// Gives the text of the CUE sheet of a Photo CD BIN file: one Mode 2 track.
[[nodiscard]] std::string photo_cd_cue_text(const std::string& bin_name);

/// Makes a Photo CD disc image. Each picture is encoded to a temporary Image Pac next to the
/// output; an Image Pac (PCD) source is copied as it is. With cdi_viewer, each picture is also
/// coded as a CD-i DYUV file, and the CDI folder gets the Dub viewer (see photo_cd_cdi.hpp). Then the writer makes the
/// BIN file and the CUE sheet, and removes the temporary files. It fails with invalid_argument when there are no
/// pictures, more than 9999, or a bad level; with conflict when an output file exists (unless
/// overwrite is set) or when cancel becomes true; with unsupported when the disc is larger than 80
/// minutes; and with the error of the reader or the encoder for a bad picture. The progress gives the
/// picture number (0 while the disc image is written) and 0 to 1 for the whole make.
[[nodiscard]] Result<PhotoCdMakeReport> make_photo_cd(
    const PhotoCdMakeSettings& settings, const std::function<void(int picture, f64 progress)>& progress = {},
    const std::atomic<bool>* cancel = nullptr);

}  // namespace dc::dub
