// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#pragma once

/// @file
/// The disc image rip: all sectors of all sessions as raw 2352-byte sectors in a BIN file, a CUE
/// sheet for the BIN file, a SUB file with the sub-channel when the drive gives it, and a CDT file
/// with the CD-TEXT packs when the disc has CD-TEXT. The audio gets
/// the read offset correction. It is for discs that
/// the audio rip cannot keep: CD-i, mixed-mode and other data discs. Run it on a worker thread.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/dub/album.hpp>
#include <deckcast/dub/disc.hpp>
#include <deckcast/dub/raw_reader.hpp>

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>
#include <vector>

namespace dc::dub {

/// The kind of the sectors of a track in an image.
enum class ImageTrackMode {
    audio,  ///< CD-DA audio.
    mode1,  ///< Mode 1 data (CD-ROM).
    mode2,  ///< Mode 2 data (CD-ROM XA, CD-i, Video CD).
};

/// Gives the CUE sheet name of a track mode with raw sectors: "AUDIO", "MODE1/2352" or "MODE2/2352".
[[nodiscard]] const char* cue_track_type(ImageTrackMode mode) noexcept;

/// Finds the mode of a data sector from its sync pattern and its mode byte. A sector with no sync
/// pattern, or with another mode, gives mode1.
[[nodiscard]] ImageTrackMode data_sector_mode(std::span<const u8> sector) noexcept;

/// The settings of an image rip.
struct ImageSettings {
    std::filesystem::path bin;  ///< The BIN file. The CUE and SUB files get the same name with their extension.
    bool write_sub{true};     ///< Also read the raw sub-channel and write it as a SUB file (12 bytes for each channel),
                              ///< when the drive gives it. A drive that does not give it gives no SUB file.
    s32 read_offset{0};       ///< The read offset of the drive in samples. Audio sample p of the image is the raw
                              ///< sample p + read_offset of the same run of audio tracks; past the run it is zero.
    int min_equal_reads{2};   ///< Equal reads that make a sector good. 1 reads each sector once.
    int max_reads{8};         ///< The most reads of a sector that does not get enough equal reads.
    u32 block_sectors{16};    ///< The sectors of each read command.
    bool defeat_cache{true};  ///< Read far from a sector before each new read of it.
    bool overwrite{false};    ///< Replace files that exist.
    bool measure_dpm{false};  ///< After the rip, measure the angles of the sectors (DPM) into a DPM file next to the
                              ///< BIN file (see cd::measure_dpm()). It takes some minutes.
    u32 dpm_samples{2000};    ///< The DPM entries.
};

/// The result of an image rip.
struct ImageReport {
    std::filesystem::path bin;                  ///< The BIN file.
    std::filesystem::path cue;                  ///< The CUE sheet.
    std::filesystem::path sub;                  ///< The SUB file, or empty.
    std::filesystem::path cdt;                  ///< The CD-TEXT file (the packs of the disc), or empty.
    std::string cue_text;                       ///< The text of the CUE sheet.
    s32 first{0};                               ///< The first sector in the image.
    s32 sectors{0};                             ///< The sectors in the image.
    std::vector<ImageTrackMode> modes;          ///< The mode of each track in the image, in TOC order.
    std::vector<s32> suspicious;                ///< Sectors that did not get enough equal reads.
    std::vector<s32> unreadable;                ///< Sectors that no read gave. The image has zeros there.
    s64 extra_reads{0};                         ///< Sector reads after the first min_equal_reads.
    std::vector<std::pair<s32, s32>> sessions;  ///< Each session: its first sector on the disc and its sectors.
    bool no_subchannel{false};  ///< True when write_sub was set but the drive did not give the sub-channel.
    s32 read_offset{0};         ///< The read offset correction of the audio, in samples.
    std::filesystem::path dpm;  ///< The DPM file, or empty.
    f64 dpm_spread{0};          ///< The mean difference between the DPM passes, in turns.
    std::string dpm_problem;    ///< Why the DPM measure failed or stopped, or empty. The image is good all the same.

    /// Tells if each sector had enough equal reads.
    [[nodiscard]] bool secure() const noexcept { return suspicious.empty() && unreadable.empty(); }
};

/// Makes the CUE sheet of an image with one BIN file: a TRACK for each track, with its mode, INDEX 00
/// for the pregap of an audio track (from DiscInfo::pregaps) and INDEX 01. The BIN file has the
/// sessions one after the other, without the gaps between them. A disc with more than one session
/// gets "REM SESSION nn" before the tracks of each session, "REM LEAD-OUT" and "REM LEAD-IN" with the
/// lengths of the gap, and "PREGAP 00:02:00" on the first track of each later session. The
/// text, the ISRCs, the catalogue number and the flags come from the arguments. When the disc has CD-TEXT and the album
/// has another title, performer or songwriter, a "REM ORIGINAL" line with the CD-TEXT value comes before the line of
/// the album value. A CD-i disc
/// gets a REM line with its disc type. A cdt_name that is not empty gives a CDTEXTFILE line. The text has CRLF line
/// ends.
[[nodiscard]] std::string make_image_cue_sheet(const DiscInfo& disc, const AlbumMetadata& album,
                                               const std::vector<ImageTrackMode>& modes, const std::string& bin_name,
                                               const std::string& cdt_name = {});

/// Gives the CD-TEXT packs for a CDTEXTFILE: the CD-TEXT of the disc with the text of the album (see
/// album_cd_text()), 18 bytes for each pack, with the CRCs. It gives nothing when the disc has no CD-TEXT or the
/// packs cannot be made.
[[nodiscard]] std::vector<u8> image_cd_text_packs(const DiscInfo& disc, const AlbumMetadata& album);

/// Rips all sessions of the disc to an image. The progress is 0 to 1. When cancel becomes true,
/// the rip stops at the next block, removes its files, and fails with conflict. With measure_dpm, the measure of the
/// angles comes after the image files: a failure or a cancel there keeps the image and sets dpm_problem. It fails with
/// conflict when a file exists and overwrite is false, and with io when it cannot write a file. A
/// sector that no read gives does not stop the rip: it is zero in the image and the report names it.
[[nodiscard]] Result<ImageReport> rip_image(RawSectorReader& reader, const DiscInfo& disc, const AlbumMetadata& album,
                                            const ImageSettings& settings,
                                            const std::function<void(f64)>& progress = {},
                                            const std::atomic<bool>* cancel = nullptr);

}  // namespace dc::dub
