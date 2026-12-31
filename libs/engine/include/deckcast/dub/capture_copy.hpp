// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// LaserDisc and tape captures for the page Copy › LaserDisc or tape and for the capture command: the facts and the
/// frames of a capture that ld-decode or vhs-decode made, and one function for all the exports. The decoders are in
/// dc_analog of core.

#include <deckcast/analog/capture.hpp>
#include <deckcast/analog/colour.hpp>
#include <deckcast/analog/disc_codes.hpp>
#include <deckcast/analog/export.hpp>
#include <deckcast/analog/sound.hpp>
#include <deckcast/base/job.hpp>
#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/fs/photo_cd.hpp>

#include <filesystem>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace dc::dub {

/// The first frame of a chapter of a LaserDisc.
struct CaptureChapter {
    u32 number{0};  ///< The number on the disc.
    u64 frame{0};   ///< The frame in the capture, from 0.
};

/// One frame for the screen or for a picture file.
struct CaptureFrame {
    u64 number{0};                ///< The frame, from 0.
    fs::PcdRgb picture;           ///< The picture with square pixels.
    analog::DiscCodes codes;      ///< The codes of the disc.
    analog::ColourReport colour;  ///< What the colour decoder measured.
    usize dropouts{0};            ///< The dropouts in the frame.
};

/// An open capture. One thread at a time can use it.
class CaptureViewer {
public:
    /// Opens a capture from any of its files, and examines its digital track.
    /// It fails with the errors of analog::open_capture().
    [[nodiscard]] static Result<std::unique_ptr<CaptureViewer>> open(const std::filesystem::path& file);

    /// Gives the facts of the capture.
    [[nodiscard]] const analog::CaptureInfo& info() const noexcept { return capture_->info(); }
    /// Gives the files of the capture.
    [[nodiscard]] const analog::CaptureFiles& files() const noexcept { return capture_->files(); }
    /// Gives the format of an analogue sound file of files().sound.
    [[nodiscard]] const analog::SoundFormat& sound(usize index) const noexcept { return capture_->sound(index); }
    /// Gives what the digital track has.
    [[nodiscard]] const analog::DigitalTrackInfo& digital() const noexcept { return digital_; }
    /// Gives the playing time in seconds.
    [[nodiscard]] f64 seconds() const noexcept;

    /// Decodes a frame.
    /// @param frame  The frame, from 0. It must be in the capture.
    [[nodiscard]] Result<CaptureFrame> frame(u64 frame);

    /// Finds the first frame of each chapter in the codes of the disc. A tape has no chapters.
    /// @param control  The progress and the cancel flag.
    [[nodiscard]] Result<std::vector<CaptureChapter>> chapters(const JobControl& control = {});

    /// Finds the frame with a picture number of a CAV disc. It fails with not_found when no frame has the number.
    /// @param picture  The picture number.
    /// @param control  The progress and the cancel flag.
    [[nodiscard]] Result<u64> find_picture(u32 picture, const JobControl& control = {});

private:
    /// Keeps the open capture.
    CaptureViewer(std::unique_ptr<analog::Capture> capture, analog::DigitalTrackInfo digital);

    std::unique_ptr<analog::Capture> capture_;
    analog::DigitalTrackInfo digital_;
    analog::ColourDecoder decoder_;
    analog::CompositeFrame composite_;
    media::VideoPicture picture_;
};

/// What an export writes.
enum class CaptureOutput : u8 {
    video,  ///< The video with its sound. The extension selects the format: .mkv (FFV1) or .mov (ProRes 422 HQ).
    frame,  ///< One frame as a picture: .png or .tiff.
    analogue_sound,  ///< An analogue sound. The extension selects the format: .wav or .flac.
    digital_sound,   ///< The digital sound of a LaserDisc: .wav or .flac.
    disc_image,      ///< The digital track of a LaserDisc as a CUE sheet with a BIN file: .cue.
};

/// The settings of export_capture().
struct CaptureExportSettings {
    CaptureOutput output{CaptureOutput::video};
    std::filesystem::path file;  ///< The file to write.
    analog::FrameRange range;    ///< The frames. CaptureOutput::frame uses only the first one.
    bool colour{true};           ///< Decode the colour.
    bool sound{true};            ///< Add the sounds to a video.
    usize sound_index{0};        ///< The analogue sound file, from 0.
    bool overwrite{false};       ///< Replace files that exist.
};

/// The result of export_capture().
struct CaptureExportReport {
    std::string summary;                ///< What the files have, for example "250 frames, 2 sound tracks".
    std::vector<std::string> warnings;  ///< The problems, for example damaged sectors.
};

/// Gives the outputs that an extension permits: the first one is the usual one. An unknown extension gives an empty
/// list.
/// @param file  The file to write.
[[nodiscard]] std::vector<CaptureOutput> capture_outputs(const std::filesystem::path& file);

/// Writes one export of a capture. It opens the capture itself, so a CaptureViewer can show it at the same time.
/// @param capture   Any file of the capture.
/// @param settings  The settings.
/// @param control   The progress and the cancel flag.
/// It fails with invalid_argument when the extension does not agree with the output, with conflict when the file
/// exists or after a cancel, and with the errors of the export.
[[nodiscard]] Result<CaptureExportReport> export_capture(const std::filesystem::path& capture,
                                                         const CaptureExportSettings& settings,
                                                         const JobControl& control = {});

/// Gives the facts of a capture as pairs of a name and a text, for example {"System", "PAL"}.
[[nodiscard]] std::vector<std::pair<std::string, std::string>> describe_capture(const CaptureViewer& capture);

/// Gives the codes of a frame as text, for example "Picture 1234, chapter 5". A frame without codes gives an empty
/// text.
[[nodiscard]] std::string describe_disc_codes(const analog::DiscCodes& codes);

/// Gives a time as "H:MM:SS".
/// @param seconds  The time. A part of a second is not shown.
[[nodiscard]] std::string capture_time(f64 seconds);

}  // namespace dc::dub
