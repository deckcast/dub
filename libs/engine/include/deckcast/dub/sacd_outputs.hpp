// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The SACD outputs of Dub (milestone 8, step 6), from an SACD album project of core `dc_sacd`: the SACD disc image
/// (with DST for the areas that ask for it), the CD layer of a hybrid disc as WAV files, a CUE sheet and a DDP
/// fileset, and the SA-CD audio DVD (a DSF file for each track, and a DVD image). The DSDIFF Edited Master is in
/// dsd_project.hpp. Run each job on a worker thread.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/sacd/image.hpp>
#include <deckcast/sacd/project.hpp>
#include <deckcast/sacd/render.hpp>

#include <atomic>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace dc::dub {

/// The choices of an SACD disc image.
struct SacdImageSettings {
    bool dst_stereo{false};       ///< Code the stereo area with DST.
    bool dst_multichannel{true};  ///< Code the multi-channel area with DST, as the Scarlet Book asks.
};

/// What an SACD disc image job did.
struct SacdImageResult {
    sacd::ImageReport image;  ///< The report of the image writer.
    u64 coded_frames{0};      ///< The frames that DST made smaller.
    u64 plain_frames{0};      ///< The frames of DST areas that stayed plain DSD (DST could not make them smaller).
    u64 bytes{0};             ///< The size of the image file.
};

/// Writes the SACD disc image of a disc (an .iso file of 2048-byte sectors without encryption) with the clip reader
/// of Dub and the DST encoder of core. It writes "<file>.part" and gives it its name at the end, so a failure or a
/// cancel (ErrorCode::conflict) leaves no file. The project must have no error in the rules check.
[[nodiscard]] Result<SacdImageResult> write_sacd_disc_image(const sacd::Project& project, const sacd::Disc& disc,
                                                            const std::filesystem::path& file,
                                                            const SacdImageSettings& settings = {},
                                                            const sacd::RenderProgressFn& progress = {},
                                                            const std::atomic<bool>* cancel = nullptr);

/// The choices of the CD layer.
struct CdLayerSettings {
    std::filesystem::path output_dir;              ///< The folder of the WAV files and the CUE sheet.
    std::optional<std::filesystem::path> ddp_dir;  ///< Also write a DDP 2.00 fileset into this folder.
    bool overwrite{false};                         ///< Replace files that exist.
};

/// What the CD layer job did.
struct CdLayerReport {
    std::vector<std::filesystem::path> tracks;  ///< The WAV file of each track.
    std::filesystem::path cue;                  ///< The CUE sheet.
    std::optional<std::filesystem::path> ddp;   ///< The DDP folder, when one was written.
    u64 sectors{0};                             ///< The CD sectors of the audio: one for each SACD frame.
    u64 clipped{0};                             ///< The samples that the 16-bit conversion clipped. 0 is good.
};

/// The limits of the CD layer: 99 tracks, 79:59:74 and tracks of at least 4 s.
inline constexpr usize kCdLayerMaxTracks = 99;
/// The most SACD frames (CD sectors) of the CD layer: 79:59:74.
inline constexpr u64 kCdLayerMaxFrames = 80 * 60 * 75 - 1;
/// The fewest SACD frames of a CD track: 4 s.
inline constexpr u64 kCdLayerMinTrackFrames = 4 * 75;

/// Makes the CD layer of a hybrid disc from its stereo area: the DSD goes through DSD to PCM of core (no delay, +6 dB)
/// to 44.1 kHz, then TPDF dither to 16 bits. One SACD frame is one CD sector (588 samples), so each track is cut at
/// the start of its SACD track, without gaps; the last track ends at its end. The track text, the ISRCs and the
/// catalog number (when it has 13 digits) come from the CD text channel of the disc. It writes "01 Title.wav" and so
/// on, "album.cue" and, with ddp_dir, a DDP fileset with CD-TEXT. It fails with invalid_argument for a disc without a
/// stereo area or outside the limits above, with conflict for a file that exists (unless overwrite) or a cancel.
[[nodiscard]] Result<CdLayerReport> write_sacd_cd_layer(const sacd::Project& project, const sacd::Disc& disc,
                                                        const CdLayerSettings& settings,
                                                        const sacd::RenderProgressFn& progress = {},
                                                        const std::atomic<bool>* cancel = nullptr);

/// The bytes of a single-layer DVD±R.
inline constexpr u64 kDvdSingleLayerBytes = 4'700'372'992;
/// The bytes of a dual-layer DVD±R.
inline constexpr u64 kDvdDualLayerBytes = 8'547'991'552;

/// The choices of an SA-CD audio DVD.
struct AudioDvdSettings {
    std::filesystem::path output_dir;          ///< The folder that gets the album folder.
    std::optional<std::filesystem::path> iso;  ///< Also an image of the album folder (ISO 9660, Joliet and UDF).
    bool overwrite{false};                     ///< Replace files that exist.
};

/// What an SA-CD audio DVD job did.
struct AudioDvdReport {
    std::filesystem::path album_dir;                  ///< The album folder.
    std::vector<std::filesystem::path> stereo;        ///< The DSF files of the stereo area, in track order.
    std::vector<std::filesystem::path> multichannel;  ///< The DSF files of the multi-channel area, in track order.
    u64 bytes{0};                                     ///< The bytes of all DSF files.
    std::optional<std::filesystem::path> iso;         ///< The image, when the settings ask for one.
    u64 iso_bytes{0};                                 ///< The size of the image.
    bool dual_layer{false};                           ///< The image needs a dual-layer DVD.
};

/// Gives the file name of a track of the SA-CD audio DVD: "01 - Title.dsf", or "01.dsf" without a title. The name is
/// safe on all file systems.
[[nodiscard]] std::string audio_dvd_track_name(usize number, const std::string& title);

/// Makes the SA-CD audio DVD of a disc, as the `dub-re-psa` rules sheet gives it: each track of each area becomes a
/// DSF file (DSD64, 4096-byte blocks, channel type 2, 6 or 7, and an ID3v2.3 tag with the title, artist, album,
/// album artist, composer, ISRC, year, track and disc). The files go into "<Album>/Stereo" and "<Album>/Multichannel".
/// Each track is cut at its start, without gaps; the last track ends at its end. DST clips are decoded, so all files
/// are plain DSD. With iso, it also builds an image of the album folder and fails with invalid_argument when the image
/// is larger than a dual-layer DVD. It fails with conflict for a file that exists (unless overwrite) or a cancel. A
/// burned DVD is not an SACD: it plays in players and computers that play DSF files.
[[nodiscard]] Result<AudioDvdReport> write_sacd_audio_dvd(const sacd::Project& project, const sacd::Disc& disc,
                                                          const AudioDvdSettings& settings,
                                                          const sacd::RenderProgressFn& progress = {},
                                                          const std::atomic<bool>* cancel = nullptr);

}  // namespace dc::dub
