// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Write any disc image to a CD: CloneCD, Alcohol 120%, Nero, DiscJuggler, Apple DMG, and CUE sheets
/// with data tracks. The image opens as the disc model of core (dc::fs::DiscImage). Its sessions and
/// tracks become the layout of the session-at-once writer of core (dc::cd::write_image_disc()), and its
/// raw sectors are the data. Run it on a worker thread.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/cd/drive.hpp>
#include <deckcast/cd/image_burn.hpp>
#include <deckcast/dub/cue_burn.hpp>
#include <deckcast/dub/data_burn.hpp>
#include <deckcast/fs/disc_image.hpp>

#include <atomic>
#include <filesystem>
#include <functional>
#include <string>
#include <vector>

namespace dc::dub {

/// How Dub writes a file that the user gives to Burn.
enum class BurnRoute : u8 {
    audio_cue,  ///< A CUE sheet with audio tracks only: burn_cue() (CD-TEXT, CD+G, write offset).
    data,       ///< A file of 2048-byte sectors (.iso, .udf): burn_data_image() (CD, DVD and BD).
    image,      ///< Another disc image, or a CUE sheet with a data track: burn_image() (CD only).
};

/// Gives the route of a file: .iso and .udf go to data, a CUE sheet with a data track or with more than
/// one session goes to image, a CUE sheet with audio only goes to audio_cue, and each other container
/// that core opens (CloneCD, Alcohol 120%, Nero, DiscJuggler, Toast, CDR, DMG) goes to image. It fails
/// with invalid_argument for a file that is not a known image, and with the errors of the reader.
[[nodiscard]] Result<BurnRoute> burn_route(const std::filesystem::path& file);

/// Makes the layout of the writer from the layout of an image. A Mode 2 track is CD-ROM XA (data form 21h)
/// in a session with the disc type 10h or 20h, and formless Mode 2 (31h) in other sessions. notes gets
/// one sentence for each part of the image that the writer does not write (CD-TEXT, the R-W sub-channel).
[[nodiscard]] cd::RawDiscLayout raw_layout_of(const fs::DiscLayout& layout, bool has_subchannel,
                                              std::vector<std::string>& notes);

/// A disc image that is ready to write: its container, its layout and the notes of raw_layout_of().
struct ImageBurnInfo {
    std::filesystem::path file;      ///< The image file.
    std::string format;              ///< The container, for example "CloneCD".
    fs::DiscLayout layout;           ///< The sessions and tracks of the image.
    std::vector<std::string> notes;  ///< What the write leaves out, one sentence each.
};

/// Opens a disc image and checks that the writer can write its layout. It fails with the errors of the
/// image and with invalid_argument for a layout that the writer refuses (see dc::cd::validate_raw_layout()).
[[nodiscard]] Result<ImageBurnInfo> read_burn_image(const std::filesystem::path& file);

/// Gives the name of the mode of a track for a table, for example "Mode 1" or "Mode 2 (XA)".
[[nodiscard]] std::string burn_track_mode(const fs::ImageTrack& track, const fs::DiscLayout& layout);

/// The settings of an image burn.
struct ImageBurnSettings {
    u16 write_kbps{0xFFFF};       ///< The write speed in kB/s (176 kB/s is 1x). 0xFFFF is the maximum.
    int copies{1};                ///< The number of discs to write, 1 to 99.
    bool test_write{false};       ///< Simulate the write: the drive does all steps with the laser at read power.
    bool keep_open{false};        ///< Leave the disc open after the last session, so that a new session can follow.
    bool eject_when_done{false};  ///< Open the tray after the last disc.
    bool verify{false};           ///< Read the data tracks of each disc again and compare them with the image.
};

/// The result of an image burn.
struct ImageBurnReport {
    std::string format;                ///< The container, for example "CloneCD".
    int copies{0};                     ///< The discs that were written (or simulated).
    bool stopped{false};               ///< True when next_disc() stopped the copies before the last one.
    int sessions{0};                   ///< The sessions on each disc.
    int tracks{0};                     ///< The tracks on each disc.
    s32 sectors{0};                    ///< The sectors from LBA 0 to the lead-out of the last session.
    std::vector<std::string> notes;    ///< What the write leaves out, one sentence each.
    std::vector<DataVerify> verified;  ///< With ImageBurnSettings::verify, the verification of each disc, in order.
};

/// Reads the data tracks (Mode 1 and Mode 2 Form 1) of the disc in the drive with READ (10) and compares
/// the 2048 bytes of user data of each sector with the image. Mode 2 Form 2 sectors and audio tracks are
/// not compared. A read that fails is read again one sector at a time; a sector that still fails counts as
/// unreadable. The progress gives 0 to 1. It fails with the errors of the image, and with conflict when
/// cancel becomes true.
[[nodiscard]] Result<DataVerify> verify_image_disc(cd::Drive& drive, fs::DiscImage& image,
                                                   const std::function<void(f64)>& progress = {},
                                                   const std::atomic<bool>* cancel = nullptr);

/// Opens a disc image and writes it to a blank CD once for each copy, with all its sessions and tracks.
/// Before each copy after the first, it opens the tray and asks next_disc(). With
/// ImageBurnSettings::verify, it verifies each disc after its write (not after a test write). The progress
/// gives 0 to 1. It fails with invalid_argument for a bad setting, with the errors of the image and of
/// dc::cd::write_image_disc(), and with conflict when cancel becomes true.
[[nodiscard]] Result<ImageBurnReport> burn_image(cd::Drive& drive, const std::filesystem::path& file,
                                                 const ImageBurnSettings& settings,
                                                 const std::function<void(f64)>& progress = {},
                                                 const NextDisc& next_disc = {},
                                                 const std::atomic<bool>* cancel = nullptr);

/// Gives one line for an image burn, for example "Wrote 1 of 1 disc(s): CloneCD, 2 sessions, 3 tracks, 74:12.30".
[[nodiscard]] std::string describe_image_burn(const ImageBurnReport& report, int asked, bool test_write);

}  // namespace dc::dub
