// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/dub/capture_copy.hpp>

#include <deckcast/base/file_bytes.hpp>
#include <deckcast/base/path.hpp>
#include <deckcast/dub/photo_cd_copy.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <optional>

namespace dc::dub {

namespace {

/// The frames between two reports of a search in the codes.
constexpr u64 kSearchStep = 256;

/// Gives a number with a noun, for example "1 frame" or "2 frames".
std::string count_text(u64 count, const std::string& noun) {
    return std::to_string(count) + " " + noun + (count == 1 ? "" : "s");
}

/// Changes a picture to RGB with square pixels. The height stays, and the width changes with the shape of the pixels.
/// @param picture  The decoded picture.
/// @param aspect   The width of a pixel when its height is 1.
fs::PcdRgb square_pixels(const media::VideoPicture& picture, f64 aspect) {
    std::vector<u8> rgba;
    analog::to_rgba(picture, rgba);
    fs::PcdRgb out;
    out.width = std::max(1U, static_cast<u32>(std::lround(picture.width * aspect)));
    out.height = picture.height;
    out.rgb.resize(usize{out.width} * out.height * 3);
    // Each new pixel is between two old pixels. The places are the same on all rows.
    struct Place {
        usize left;
        usize right;
        u32 share;  // The part of the right pixel, from 0 to 256.
    };
    std::vector<Place> places(out.width);
    const f64 step = static_cast<f64>(picture.width) / out.width;
    for (u32 x = 0; x < out.width; ++x) {
        const f64 at = std::clamp((x + 0.5) * step - 0.5, 0.0, static_cast<f64>(picture.width - 1));
        const auto left = static_cast<usize>(at);
        places[x] = {left * 4, std::min<usize>(left + 1, picture.width - 1) * 4,
                     static_cast<u32>((at - static_cast<f64>(left)) * 256.0)};
    }
    for (u32 y = 0; y < out.height; ++y) {
        const u8* from = rgba.data() + usize{y} * picture.width * 4;
        u8* to = out.rgb.data() + usize{y} * out.width * 3;
        for (const Place& place : places) {
            for (usize c = 0; c < 3; ++c) {
                *to++ = static_cast<u8>(
                    (from[place.left + c] * (256 - place.share) + from[place.right + c] * place.share + 128) >> 8U);
            }
        }
    }
    return out;
}

/// Gives the width of a pixel when its height is 1.
f64 pixel_aspect(const analog::CaptureInfo& info) {
    return analog::traits_of(info.system).pixel_aspect * (info.widescreen ? 4.0 / 3.0 : 1.0);
}

/// Gives the format of a sound file from its extension.
media::Codec sound_codec(const std::filesystem::path& file) {
    return lower_extension(file) == ".flac" ? media::Codec::flac : media::Codec::wav;
}

/// Adds the numbers of the damaged and missing sectors to a report.
void add_image_warnings(const analog::DigitalImageReport& image, CaptureExportReport& out) {
    if (image.missing > 0) {
        out.warnings.push_back("Sectors that are not in the capture: " + std::to_string(image.missing) +
                               ". The image has zeros in their place.");
    }
    if (image.damaged > 0) {
        out.warnings.push_back("Sectors with bytes that are not correct: " + std::to_string(image.damaged) + ".");
    }
    if (image.first_sector > 0) {
        out.warnings.push_back("The image starts at " + capture_time(image.first_sector / 75.0) +
                               " of the disc, because the capture starts there.");
    }
}

/// Writes one frame as a picture.
Result<CaptureExportReport> export_frame(const std::filesystem::path& capture, const CaptureExportSettings& settings) {
    auto viewer = CaptureViewer::open(capture);
    if (!viewer.ok()) {
        return viewer.error();
    }
    auto frame = viewer.value()->frame(settings.range.first);
    if (!frame.ok()) {
        return frame.error();
    }
    const fs::PcdRgb& picture = frame.value().picture;
    const bool png = lower_extension(settings.file) == ".png";
    auto bytes = encode_picture(picture, png ? PictureFormat::png : PictureFormat::tiff);
    if (!bytes.ok()) {
        return bytes.error();
    }
    OutputFiles files;
    auto part = files.add(settings.file, settings.overwrite);
    if (!part.ok()) {
        return part.error();
    }
    if (auto written = write_file_atomic(part.value(), bytes.value()); !written.ok()) {
        return written.error();
    }
    if (auto saved = files.commit(); !saved.ok()) {
        return saved.error();
    }
    CaptureExportReport out;
    out.summary = "Frame " + std::to_string(settings.range.first + 1) + ", " + std::to_string(picture.width) + " x " +
                  std::to_string(picture.height);
    return out;
}

/// Writes the video.
Result<CaptureExportReport> export_video(analog::Capture& capture, const CaptureExportSettings& settings,
                                         const JobControl& control) {
    analog::VideoExportOptions options;
    options.kind = lower_extension(settings.file) == ".mov" ? media::VideoFileKind::prores : media::VideoFileKind::ffv1;
    options.range = settings.range;
    options.colour.colour = settings.colour;
    options.analogue_sound = options.digital_sound = settings.sound;
    options.overwrite = settings.overwrite;
    auto report = analog::VideoExport(capture, settings.file, options).run(control);
    if (!report.ok()) {
        return report.error();
    }
    CaptureExportReport out;
    out.summary =
        count_text(report.value().frames, "frame") + ", " + count_text(report.value().sound_tracks, "sound track");
    if (settings.colour && report.value().grey_frames > 0) {
        out.warnings.push_back("Grey frames: " + std::to_string(report.value().grey_frames) +
                               ". They have no colour signal that Dub can decode.");
    }
    return out;
}

/// Writes one sound.
Result<CaptureExportReport> export_sound(const analog::Capture& capture, const CaptureExportSettings& settings,
                                         const JobControl& control) {
    analog::SoundExportOptions options;
    options.codec = sound_codec(settings.file);
    options.range = settings.range;
    options.digital = settings.output == CaptureOutput::digital_sound;
    options.index = settings.sound_index;
    options.overwrite = settings.overwrite;
    auto report = analog::SoundExport(capture, settings.file, options).run(control);
    if (!report.ok()) {
        return report.error();
    }
    CaptureExportReport out;
    out.summary = count_text(report.value().samples, "sample");
    return out;
}

/// Writes the digital track as a disc image.
Result<CaptureExportReport> export_image(const analog::Capture& capture, const CaptureExportSettings& settings,
                                         const JobControl& control) {
    analog::DigitalImageOptions options;
    options.range = settings.range;
    options.overwrite = settings.overwrite;
    auto report = analog::DigitalImageExport(capture, settings.file, options).run(control);
    if (!report.ok()) {
        return report.error();
    }
    const analog::DigitalImageReport& image = report.value();
    CaptureExportReport out;
    out.summary = count_text(image.sectors, "sector") + ", " + count_text(image.tracks, "track") + " (" +
                  std::to_string(image.data_tracks) + " with data)";
    add_image_warnings(image, out);
    return out;
}

}  // namespace

/// Keeps the capture and makes its colour decoder.
CaptureViewer::CaptureViewer(std::unique_ptr<analog::Capture> capture, analog::DigitalTrackInfo digital)
    : capture_(std::move(capture)), digital_(std::move(digital)), decoder_(capture_->info()) {}

/// Opens the set. A digital track that cannot be read does not stop the open.
Result<std::unique_ptr<CaptureViewer>> CaptureViewer::open(const std::filesystem::path& file) {
    auto capture = analog::open_capture(file);
    if (!capture.ok()) {
        return capture.error();
    }
    auto digital = analog::examine_digital_track(*capture.value());
    return std::unique_ptr<CaptureViewer>(new CaptureViewer(
        std::move(capture).value(), digital.ok() ? std::move(digital).value() : analog::DigitalTrackInfo{}));
}

/// Uses the frame rate of the system.
f64 CaptureViewer::seconds() const noexcept {
    const auto& traits = analog::traits_of(info().system);
    return static_cast<f64>(info().frames) * traits.rate_den / traits.rate_num;
}

/// Reads the frame, decodes its colour and makes the pixels square.
Result<CaptureFrame> CaptureViewer::frame(u64 frame) {
    if (auto read = capture_->read(frame, composite_); !read.ok()) {
        return read.error();
    }
    CaptureFrame out;
    out.number = frame;
    out.colour = decoder_.decode(composite_, picture_);
    out.picture = square_pixels(picture_, pixel_aspect(info()));
    out.codes = analog::decode_disc_codes(composite_.codes, info().system);
    out.dropouts = composite_.dropouts.size();
    return out;
}

/// Reads the codes of all frames. A code that is wrong on one frame does not make a chapter: the next frame with a
/// chapter code must have the same number.
Result<std::vector<CaptureChapter>> CaptureViewer::chapters(const JobControl& control) {
    std::vector<CaptureChapter> out;
    if (!info().tape_format.empty()) {
        return out;
    }
    std::optional<CaptureChapter> candidate;
    for (u64 frame = 0; frame < info().frames; ++frame) {
        if (frame % kSearchStep == 0) {
            control.report(frame, info().frames);
            if (auto go = control.check(); !go.ok()) {
                return go.error();
            }
        }
        auto codes = capture_->read_codes(frame);
        if (!codes.ok()) {
            return codes.error();
        }
        const auto chapter = analog::decode_disc_codes(codes.value(), info().system).chapter;
        if (!chapter || (!out.empty() && out.back().number == *chapter)) {
            candidate.reset();
        } else if (candidate && candidate->number == *chapter) {
            out.push_back(*candidate);
            candidate.reset();
        } else {
            candidate = CaptureChapter{*chapter, frame};
        }
    }
    return out;
}

/// Reads the codes from the start until the number is found.
Result<u64> CaptureViewer::find_picture(u32 picture, const JobControl& control) {
    for (u64 frame = 0; frame < info().frames; ++frame) {
        if (frame % kSearchStep == 0) {
            control.report(frame, info().frames);
            if (auto go = control.check(); !go.ok()) {
                return go.error();
            }
        }
        auto codes = capture_->read_codes(frame);
        if (!codes.ok()) {
            return codes.error();
        }
        if (analog::decode_disc_codes(codes.value(), info().system).picture == picture) {
            return frame;
        }
    }
    return fail(ErrorCode::not_found, "The capture has no picture " + std::to_string(picture));
}

/// Compares the extension with the formats that the exports write.
std::vector<CaptureOutput> capture_outputs(const std::filesystem::path& file) {
    const std::string extension = lower_extension(file);
    if (extension == ".mkv" || extension == ".mov") {
        return {CaptureOutput::video};
    }
    if (extension == ".png" || extension == ".tiff" || extension == ".tif") {
        return {CaptureOutput::frame};
    }
    if (extension == ".wav" || extension == ".flac") {
        return {CaptureOutput::analogue_sound, CaptureOutput::digital_sound};
    }
    if (extension == ".cue") {
        return {CaptureOutput::disc_image};
    }
    return {};
}

/// Checks the extension, then runs the export of the output.
Result<CaptureExportReport> export_capture(const std::filesystem::path& capture, const CaptureExportSettings& settings,
                                           const JobControl& control) {
    const auto outputs = capture_outputs(settings.file);
    if (std::find(outputs.begin(), outputs.end(), settings.output) == outputs.end()) {
        return fail(ErrorCode::invalid_argument,
                    "This export cannot write a file with the extension \"" + lower_extension(settings.file) + "\"");
    }
    if (settings.output == CaptureOutput::frame) {
        return export_frame(capture, settings);
    }
    auto open = analog::open_capture(capture);
    if (!open.ok()) {
        return open.error();
    }
    switch (settings.output) {
        case CaptureOutput::video: return export_video(*open.value(), settings, control);
        case CaptureOutput::disc_image: return export_image(*open.value(), settings, control);
        default: return export_sound(*open.value(), settings, control);
    }
}

/// Makes one pair for each fact that the capture has.
std::vector<std::pair<std::string, std::string>> describe_capture(const CaptureViewer& capture) {
    const analog::CaptureInfo& info = capture.info();
    std::vector<std::pair<std::string, std::string>> out;
    const bool tape = !info.tape_format.empty() || info.separate_chroma;
    out.emplace_back("Source", tape ? (info.tape_format.empty() ? "Tape" : info.tape_format + " tape") : "LaserDisc");
    out.emplace_back("System", info.system == analog::VideoSystem::other && !info.system_name.empty()
                                   ? info.system_name
                                   : analog::to_string(info.system));
    out.emplace_back("Length", capture_time(capture.seconds()) + ", " + count_text(info.frames, "frame"));
    if (info.widescreen) {
        out.emplace_back("Picture", "Widescreen (16:9)");
    }
    for (usize i = 0; i < capture.files().sound.size(); ++i) {
        const analog::SoundFormat& sound = capture.sound(i);
        out.emplace_back(
            capture.files().sound.size() == 1 ? "Analogue sound" : "Analogue sound " + std::to_string(i + 1),
            std::to_string(sound.rate) + " Hz, " + std::to_string(sound.bits) + " bits, " +
                count_text(sound.channels, "channel"));
    }
    const analog::DigitalTrackInfo& digital = capture.digital();
    if (!capture.files().digital.empty()) {
        out.emplace_back("Digital track", !digital.present ? "No signal" : digital.data ? "Data" : "Sound");
    }
    if (!info.decoder.empty()) {
        out.emplace_back("Decoder", info.decoder);
    }
    return out;
}

/// Joins the texts of the codes that the frame has.
std::string describe_disc_codes(const analog::DiscCodes& codes) {
    std::vector<std::string> parts;
    if (codes.lead_in) {
        parts.emplace_back("Lead-in");
    }
    if (codes.lead_out) {
        parts.emplace_back("Lead-out");
    }
    if (codes.picture) {
        parts.push_back("Picture " + std::to_string(*codes.picture));
    }
    if (codes.minutes) {
        const u32 seconds = codes.hours.value_or(0) * 3600 + *codes.minutes * 60 + codes.seconds.value_or(0);
        parts.push_back("Disc time " + capture_time(seconds));
    }
    if (codes.chapter) {
        parts.push_back("chapter " + std::to_string(*codes.chapter));
    }
    if (codes.picture_stop) {
        parts.emplace_back("stop");
    }
    std::string out;
    for (const std::string& part : parts) {
        out += (out.empty() ? "" : ", ") + part;
    }
    if (!out.empty()) {
        out.front() =
            static_cast<char>(out.front() >= 'a' && out.front() <= 'z' ? out.front() - 'a' + 'A' : out.front());
    }
    return out;
}

/// Writes the hours without a zero at the front.
std::string capture_time(f64 seconds) {
    const auto whole = static_cast<unsigned long long>(std::max(seconds, 0.0));
    std::array<char, 40> text{};
    std::snprintf(text.data(), text.size(), "%llu:%02llu:%02llu", whole / 3600, whole / 60 % 60, whole % 60);
    return text.data();
}

}  // namespace dc::dub
