// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#pragma once

/// @file
/// Copy CD: read an audio CD securely to an image in the temporary folder (a BIN file of raw audio and
/// a CUE sheet with the layout), then write each copy from the image, with one drive or with two
/// drives. The layout comes from the TOC and the Q sub-channel (pregaps, index marks, ISRCs, the
/// catalogue number and the flags) and the CD-TEXT of the disc. Dub never writes a copy from encoded
/// files. Run it on a worker thread.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/cd/burn.hpp>
#include <deckcast/cd/cdtext.hpp>
#include <deckcast/cd/copy.hpp>
#include <deckcast/cd/drive.hpp>
#include <deckcast/cd/ripper.hpp>
#include <deckcast/cd/toc.hpp>
#include <deckcast/formats/cue.hpp>

#include "deckcast/dub/cue_burn.hpp"
#include "deckcast/dub/disc_verify.hpp"
#include "deckcast/dub/raw_reader.hpp"

#include <atomic>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace dc::dub {

/// The disc to copy: its TOC, its Q sub-channel, a reader of its audio, a reader of its R-W
/// sub-channel, and its CD-TEXT.
struct CopySource {
    cd::Toc toc;                        ///< The TOC of the disc.
    cd::QSource q;                      ///< Reads the Q sub-channel of a sector.
    cd::SectorReader* reader{nullptr};  ///< Reads the audio. It must live until the read ends.
    RawSectorReader* raw{nullptr};      ///< Reads the R-W data (CD+G). nullptr: the copy has no R-W data.
    std::optional<cd::CdText> cd_text;  ///< The CD-TEXT of the disc, if it has one.
};

/// The settings of a copy.
struct CopySettings {
    std::filesystem::path temp_dir;  ///< The folder of the image. It must have space for the whole disc.
    cd::RipOptions rip;              ///< The secure read: the read offset of the source drive, the reads.
    /// The layout scan: ISRCs, catalogue number, and index marks (on by default for a copy).
    cd::ScanOptions scan{[] {
        cd::ScanOptions options;
        options.find_indexes = true;
        return options;
    }()};
    bool cd_text{true};          ///< Copy the CD-TEXT of the disc.
    bool cdg{true};              ///< Copy the R-W data of a CD+G, CD+EG or CD+MIDI disc.
    int copies{1};               ///< The number of discs to write, 1 to 99.
    u16 write_kbps{0xFFFF};      ///< The write speed in kB/s (176 kB/s is 1x). 0xFFFF is the maximum.
    bool test_write{false};      ///< Simulate the writes.
    int write_offset{0};         ///< The write offset of the target drive, in samples.
    bool keep_image{false};      ///< Keep the image files after the last copy.
    bool verify{false};          ///< Read each copy again after the write and compare it with the image.
    VerifySettings verify_with;  ///< The settings of the verification: the read offset of the target drive.
};

/// The image of a disc in the temporary folder.
struct CopyImage {
    cd::DiscLayout layout;        ///< The layout to write.
    cd::DiscRip rip;              ///< The result of the secure read of each track.
    std::filesystem::path bin;    ///< The raw audio from LBA 0: 16-bit little-endian stereo.
    std::filesystem::path cue;    ///< A CUE sheet of the BIN file, which the burn command can also write.
    std::filesystem::path cdg;    ///< The R-W data from LBA 0 (96 bytes for each sector), or empty.
    formats::CueSheet cue_sheet;  ///< The parsed CUE sheet.
};

/// The result of a copy.
struct CopyReport {
    CopyImage image;                   ///< The image and the read.
    int copies{0};                     ///< The discs that were written (or simulated).
    bool stopped{false};               ///< True when next_disc() stopped the copies before the last one.
    bool kept{false};                  ///< True when the image files are still in the temporary folder.
    std::vector<DiscVerify> verified;  ///< With CopySettings::verify, the verification of each copy, in order.
};

/// Fails with conflict when a folder has less free space than bytes, with a message that gives both
/// sizes. A folder that does not exist fails with not_found.
[[nodiscard]] Result<void> check_temp_space(const std::filesystem::path& folder, u64 bytes);

/// Makes the CUE sheet of a layout with one BINARY file: the index marks, the ISRCs, the flags, the
/// catalogue number, and the titles and performers of the first CD-TEXT block.
[[nodiscard]] formats::CueSheet copy_cue_sheet(const cd::DiscLayout& layout, const std::string& bin_name);

/// Reads a disc to an image: the layout scan, the CD-TEXT, a check of the free space, and the secure
/// read of the whole audio stream into "copy.bin" with "copy.cue" in the temporary folder. A file
/// that exists is replaced. When the source has a raw reader, CopySettings::cdg is set, and the disc
/// has CD+G or CD+EG graphics, the R-W data of the whole disc goes into "copy.cdg" and the layout
/// gets rw_subcode. The burn command also writes "copy.cdg" with "copy.cue". The progress gives 0 to 1. It fails with
/// the error of a step, with conflict when the folder is too small or cancel becomes true, and with io for a file
/// error. A read with suspicious sectors does not fail: see CopyImage::rip.
[[nodiscard]] Result<CopyImage> read_copy_image(const CopySource& source, const CopySettings& settings,
                                                const std::function<void(f64)>& progress = {},
                                                const std::atomic<bool>* cancel = nullptr);

/// Reads the audio CD in a drive to an image: the TOC, the Q sub-channel, the CD-TEXT (with
/// CopySettings::cd_text), the audio and the R-W data (with CopySettings::cdg). See read_copy_image().
[[nodiscard]] Result<CopyImage> read_drive_image(cd::Drive& drive, const CopySettings& settings,
                                                 const std::function<void(f64)>& progress = {},
                                                 const std::atomic<bool>* cancel = nullptr);

/// Removes the BIN file, the CUE sheet and the R-W data of an image. A file that is not there is not an error.
void remove_copy_image(const CopyImage& image) noexcept;

/// Writes the image once for each copy, at once (DAO), with the R-W data when the image has it. With ask_first, it asks
/// next_disc() for the first disc too (one drive: the original is in it). Before each next disc it opens the tray. With
/// CopySettings::verify, it verifies each copy after its write (not after a test write). The
/// progress gives 0 to 1. It fails like dc::cd::write_disc() and with conflict when cancel becomes true.
[[nodiscard]] Result<CopyReport> write_copies(cd::Drive& target, CopyImage image, const CopySettings& settings,
                                              bool ask_first, const std::function<void(f64)>& progress = {},
                                              const NextDisc& next_disc = {},
                                              const std::atomic<bool>* cancel = nullptr);

/// Copies the audio CD in source: reads it to an image, then writes the copies in target. When target
/// is nullptr, the same drive writes: Dub opens the tray and asks for a blank disc. The image files
/// are removed at the end unless keep_image is set. The progress gives 0 to 0.5 for the read and 0.5
/// to 1 for the writes.
[[nodiscard]] Result<CopyReport> copy_cd(cd::Drive& source, cd::Drive* target, const CopySettings& settings,
                                         const std::function<void(f64)>& progress = {}, const NextDisc& next_disc = {},
                                         const std::atomic<bool>* cancel = nullptr);

}  // namespace dc::dub
