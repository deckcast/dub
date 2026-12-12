// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
//
// The CD-i part of a new Photo CD: the original Dub viewer program and the pictures again in the
// DYUV coding of the CD-i, in the CDI folder. A CD-i player starts the viewer from the
// application identifier of the disc. The formats are in docs/photo-cd-viewer.md.
#pragma once

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/fs/photo_cd.hpp>

#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace dc::dub {

/// The path of the viewer on the disc, which is also the application identifier of the volume.
inline constexpr std::string_view kPhotoCdViewerPath = "CDI/CDI_DCPC.APP";

/// The file name of the viewer in the CDI folder.
inline constexpr std::string_view kPhotoCdViewerFile = "CDI_DCPC.APP";

/// The name of the OS-9 module of the viewer.
inline constexpr std::string_view kPhotoCdViewerModule = "cdi_dcpc";

/// The file name of the picture index in the CDI folder.
inline constexpr std::string_view kPhotoCdIndexFile = "PICTURES.DAT";

/// The width of a CD-i picture in pixels.
inline constexpr u32 kCdiPictureWidth = 384;

/// The height of a CD-i picture in lines (a 625-line display).
inline constexpr u32 kCdiPictureHeight = 280;

/// The height of the part of a CD-i picture that a 525-line display shows too. The picture is
/// fitted into these lines, in the middle of the 280.
inline constexpr u32 kCdiSafeHeight = 240;

/// The size of one picture file: the DYUV pixels, then the 3 start values (Y, U, V) of each line.
inline constexpr u64 kCdiPictureBytes = u64{kCdiPictureWidth} * kCdiPictureHeight + 3 * kCdiPictureHeight;

/// Gives the 68000 machine code of the viewer, from player/photocd. The entry point is at offset 0.
[[nodiscard]] std::span<const u8> photo_cd_viewer_code() noexcept;

/// Gives the viewer as an OS-9 program module, for the CDI folder.
[[nodiscard]] Result<std::vector<u8>> photo_cd_viewer_module();

/// Gives the bytes of the picture index: "DCPV", version 1, the number of pictures, the hold time
/// in seconds (0: the next picture comes only with a click), and 6 zero bytes.
[[nodiscard]] std::vector<u8> photo_cd_cdi_index(u16 count, u16 hold_seconds);

/// Gives the file name of picture number (from 1) in the CDI folder, for example "P0001.DYV".
[[nodiscard]] std::string photo_cd_cdi_picture_name(usize number);

/// Fits an upright picture into the middle 384 x 240 pixels of a black 384 x 280 picture, codes
/// it as DYUV, and gives the picture file (kCdiPictureBytes). It fails with invalid_argument when
/// the picture is empty.
[[nodiscard]] Result<std::vector<u8>> photo_cd_cdi_picture(const fs::PcdRgb& upright);

}  // namespace dc::dub
