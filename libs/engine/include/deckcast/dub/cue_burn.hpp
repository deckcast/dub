// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#pragma once

/// @file
/// Write an audio CD from a CUE sheet: the sheet and its audio files (WAV, FLAC and the other formats
/// that FFmpeg reads, or raw BIN files) become a disc layout of core (dc::cd::DiscLayout), an audio
/// stream and CD-TEXT. Then the drive writes the disc at once, one or more times. Run it on a worker
/// thread: it decodes each file once to find its length before the write starts.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/cd/burn.hpp>
#include <deckcast/cd/drive.hpp>
#include <deckcast/formats/cue.hpp>

#include "deckcast/dub/disc_verify.hpp"

#include <atomic>
#include <filesystem>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace dc::dub {

/// The sample frames (44.1 kHz stereo) in one CD sector.
inline constexpr s64 kFramesPerSector = 588;

/// How Dub reads an audio file of a CUE sheet.
enum class BurnFileKind {
    decoded,            ///< A file that FFmpeg decodes (FILE type WAVE, AIFF or MP3, also FLAC and others).
    raw_little_endian,  ///< FILE type BINARY: 16-bit little-endian stereo samples with no header.
    raw_big_endian,     ///< FILE type MOTOROLA: 16-bit big-endian stereo samples with no header.
    /// FILE type BINARY with TRACK type CDG: sectors of 2448 bytes, each 2352 bytes of 16-bit
    /// little-endian stereo samples, then 96 bytes of R-W sub-channel data (four packs of 24 bytes, as
    /// in a .cdg file).
    raw_cdg,
};

/// One part of the audio stream of a disc: audio from a file, or silence.
struct BurnSegment {
    std::filesystem::path file;                ///< The audio file. Empty for silence.
    BurnFileKind kind{BurnFileKind::decoded};  ///< How to read the file.
    s64 first{0};                              ///< The first sample frame in the file.
    s64 frames{0};                             ///< The number of sample frames.
    /// The .cdg file of the audio file (96 bytes of R-W data for each sector of the file), or empty.
    std::filesystem::path cdg;
};

/// A CUE sheet that is ready to write.
struct CueBurnPlan {
    /// The tracks, the catalogue number and the CD-TEXT. rw_subcode is true when a file has CD+G data.
    cd::DiscLayout layout;
    std::vector<BurnSegment> segments;  ///< The audio stream from LBA 0 (index 1 of track 1) to the lead-out.
    std::vector<std::string> notes;     ///< What Dub changed or did not use in the sheet, one sentence each.
};

/// The settings of a plan.
struct CueBurnPlanOptions {
    bool cd_text{true};  ///< Write the TITLE, PERFORMER and SONGWRITER lines as CD-TEXT.
    /// Write the CD+G graphics of a .cdg file next to an audio file (the same name with the extension
    /// .cdg, as a rip writes it) in the R-W sub-channel of the sectors of that file.
    bool cdg_files{true};
};

/// Makes the plan of a parsed CUE sheet. The file names are relative to folder. A TRACK of type CDG
/// must be in a BINARY file with sectors of 2448 bytes (see BurnFileKind::raw_cdg); all tracks of
/// that file must be CDG tracks. With CueBurnPlanOptions::cdg_files, an audio file with a .cdg file
/// next to it gets the R-W data of that file: the first 96 bytes for the first sector of the audio
/// file, and so on. Sectors after the end of the .cdg file get zero R-W data. A file that is not
/// there can have another audio extension (for example .flac for .wav); the notes then name the file
/// that Dub uses. Each file is decoded once for its exact length. A file that does not end on a whole
/// sector gets silence to the end of the sector. A file that is not 44.1 kHz stereo is converted.
///
/// It fails with invalid_argument for a sheet with no track, a track without INDEX 01, indexes that
/// are not in order or outside their file, and a layout that does not follow the Red Book rules (for
/// example a track shorter than 4 seconds). It fails with unsupported for a data track and for audio
/// before INDEX 01 of track 1 (a hidden track). It fails with not_found for a file that is not there,
/// with the decoder error for a file that does not decode, and with conflict when cancel becomes true.
/// The progress gives 0 to 1 as the files are checked.
[[nodiscard]] Result<CueBurnPlan> plan_cue_burn(const formats::CueSheet& sheet, const std::filesystem::path& folder,
                                                const CueBurnPlanOptions& options = {},
                                                const std::function<void(f64)>& progress = {},
                                                const std::atomic<bool>* cancel = nullptr);

/// Reads a CUE sheet file and makes its plan, with the file names relative to the folder of the sheet.
[[nodiscard]] Result<CueBurnPlan> read_cue_burn(const std::filesystem::path& cue,
                                                const CueBurnPlanOptions& options = {},
                                                const std::function<void(f64)>& progress = {},
                                                const std::atomic<bool>* cancel = nullptr);

/// Gives the audio stream of a plan as a source for the writer: 16-bit little-endian stereo, from LBA 0.
/// Each call gives the next bytes. The source opens one file at a time. It fails with io when a file
/// is shorter than it was when the plan was made, and with conflict when cancel becomes true.
[[nodiscard]] cd::BurnSource burn_stream(const CueBurnPlan& plan, const std::atomic<bool>* cancel = nullptr);

/// Gives the R-W sub-channel of a plan as a source for the writer: 96 bytes for each sector from LBA 0,
/// in the order of the audio stream. Sectors from a CDG file give their R-W data; other sectors give
/// zeros. Use it when plan.layout.rw_subcode is true. It fails like burn_stream().
[[nodiscard]] cd::BurnSource burn_subcode(const CueBurnPlan& plan, const std::atomic<bool>* cancel = nullptr);

/// The settings of a write.
struct BurnSettings {
    u16 write_kbps{0xFFFF};       ///< The write speed in kB/s (176 kB/s is 1x). 0xFFFF is the maximum.
    int copies{1};                ///< The number of discs to write, 1 to 99.
    bool test_write{false};       ///< Simulate the write: the drive does all steps with the laser at read power.
    int write_offset{0};          ///< The write offset of the drive, in samples. Positive values move the audio later.
    CueBurnPlanOptions plan;      ///< The settings of the plan.
    bool eject_when_done{false};  ///< Open the tray after the last disc.
    bool verify{false};           ///< Read each disc again after the write and compare it with the image.
    VerifySettings verify_with;   ///< The settings of the verification: the read offset of the drive.
};

/// The result of a write.
struct BurnReport {
    int copies{0};                     ///< The discs that were written (or simulated).
    bool stopped{false};               ///< True when next_disc() stopped the copies before the last one.
    int tracks{0};                     ///< The number of tracks on each disc.
    s32 sectors{0};                    ///< The sectors from LBA 0 to the lead-out.
    bool cd_text{false};               ///< True when the discs have CD-TEXT.
    bool cdg{false};                   ///< True when the discs have R-W sub-channel data (CD+G graphics).
    std::vector<std::string> notes;    ///< The notes of the plan.
    std::vector<DiscVerify> verified;  ///< With BurnSettings::verify, the verification of each disc, in order.
};

/// Asks for the next blank disc before copy number copy (2 and up). Dub opens the tray before it calls
/// this. Return false to stop the copies.
using NextDisc = std::function<bool(int copy)>;

/// The copies of a burn job and their share of the progress.
struct CopyPlan {
    int copies{1};                                         ///< The number of discs to write.
    bool verify{false};                                    ///< Verify each disc after its write.
    bool ask_first{false};                                 ///< Ask for the first disc too.
    f64 start{0.0};                                        ///< The progress before the first copy.
    std::string_view cancelled{"The burn was cancelled"};  ///< The error text of a cancelled job.
};

/// What burn_copies() did.
struct CopyRun {
    int copies{0};        ///< The discs that were written.
    bool stopped{false};  ///< True when next_disc() stopped the copies.
};

/// Writes one copy and gives the progress of the write (0 to 1) to on_write. on_write gives false
/// when the job is cancelled.
using WriteCopy = std::function<Result<void>(int copy, const cd::BurnProgress& on_write)>;

/// Verifies the disc of one copy and gives the progress of the check (0 to 1) to on_verify.
using VerifyCopy = std::function<Result<void>(int copy, const std::function<void(f64)>& on_verify)>;

/// Runs the copies of a burn job: for each copy after the first (and the first with ask_first), it
/// opens the tray and calls next_disc(), then it calls write and, with plan.verify, verify. The
/// progress goes from plan.start to 1 with an equal share for each copy; the verify takes half of
/// the share. A write error stops the job; when the cancel flag is set, the error is conflict with
/// the plan.cancelled text. It does not eject the last disc and does not send the progress 1.
[[nodiscard]] Result<CopyRun> burn_copies(cd::Drive& drive, const CopyPlan& plan,
                                          const std::function<void(f64)>& progress, const NextDisc& next_disc,
                                          const std::atomic<bool>* cancel, const WriteCopy& write,
                                          const VerifyCopy& verify);

/// Makes the plan of a CUE sheet file (see read_cue_burn()), then writes it at once (DAO) one time for
/// each copy. With BurnSettings::verify, it verifies each disc after its write (not after a test
/// write): a disc that is not the same does not stop the copies, the report has its result. The
/// progress is 0 to 1 for the whole job: the first tenth is the check of the files. It fails like read_cue_burn() and
/// dc::cd::write_disc(), with invalid_argument for a bad setting, and with conflict when cancel becomes true. A write
/// that stops leaves a CD-R that cannot be used.
[[nodiscard]] Result<BurnReport> burn_cue(cd::Drive& drive, const std::filesystem::path& cue,
                                          const BurnSettings& settings, const std::function<void(f64)>& progress = {},
                                          const NextDisc& next_disc = {}, const std::atomic<bool>* cancel = nullptr);

/// Makes the plan of a CUE sheet file (see read_cue_burn()) and verifies the disc in the drive against
/// it: see verify_against(). The progress is 0 to 1: the first tenth is the check of the files. It
/// fails like read_cue_burn() and verify_against().
[[nodiscard]] Result<DiscVerify> verify_cue(cd::Drive& drive, const std::filesystem::path& cue,
                                            const VerifySettings& settings = {}, const CueBurnPlanOptions& options = {},
                                            const std::function<void(f64)>& progress = {},
                                            const std::atomic<bool>* cancel = nullptr);

}  // namespace dc::dub
