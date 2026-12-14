// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include "deckcast/dub/image_burn.hpp"

#include "deckcast/dub/time_format.hpp"

#include <deckcast/cd/crc.hpp>

#include <algorithm>
#include <cctype>
#include <memory>
#include <string>

namespace dc::dub {

namespace {

/// The bytes of one raw sector.
constexpr usize kRawBytes = 2352;

/// The bytes of user data in one data sector.
constexpr usize kUserBytes = 2048;

/// The sectors in one read of the verification.
constexpr s32 kVerifyBlock = 26;

/// The most LBAs that a verification lists.
constexpr usize kMaxListed = 100;

/// Tells if cancel is set.
bool cancelled(const std::atomic<bool>* cancel) {
    return cancel != nullptr && cancel->load();
}

/// Gives the extension of a file in lower case, with the dot.
std::string lower_extension(const std::filesystem::path& file) {
    std::string ext = file.extension().string();
    std::transform(ext.begin(), ext.end(), ext.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return ext;
}

/// Gives the sector form of a track of an image.
cd::SectorForm form_of(const fs::ImageTrack& track, u8 disc_type) {
    switch (track.mode) {
        case fs::TrackMode::audio: return cd::SectorForm::audio;
        case fs::TrackMode::mode1: return cd::SectorForm::mode1;
        case fs::TrackMode::mode2:
            return disc_type == 0x10 || disc_type == 0x20 ? cd::SectorForm::mode2_xa : cd::SectorForm::mode2_formless;
    }
    return cd::SectorForm::audio;
}

/// Gives the offset of the 2048 bytes of user data in a raw data sector, or 0 for a sector without
/// them (a Mode 2 Form 2 sector, or a sector that is not Mode 1 or Mode 2).
usize user_data_offset(std::span<const u8> sector) {
    if (sector[15] == 1) {
        return 16;
    }
    if (sector[15] == 2 && (sector[18] & 0x20U) == 0) {
        return 24;
    }
    return 0;
}

}  // namespace

/// Gives the route of a file.
Result<BurnRoute> burn_route(const std::filesystem::path& file) {
    if (is_data_image_name(file)) {
        return BurnRoute::data;
    }
    const auto format = fs::detect_image_format(file);
    if (format == fs::ImageFormat::unknown) {
        return fail(ErrorCode::invalid_argument, "Dub cannot write this file: it is not a CUE sheet or a disc image");
    }
    if (format != fs::ImageFormat::cue || lower_extension(file) != ".cue") {
        return BurnRoute::image;
    }
    auto image = fs::open_disc_image(file);
    if (!image.ok()) {
        // A CUE sheet with WAVE, FLAC or MP3 files is an audio sheet: core does not decode them.
        return image.error().code == ErrorCode::unsupported ? Result<BurnRoute>(BurnRoute::audio_cue)
                                                            : Result<BurnRoute>(image.error());
    }
    const auto& layout = image.value()->layout();
    const bool data = std::any_of(layout.tracks.begin(), layout.tracks.end(),
                                  [](const fs::ImageTrack& t) { return t.mode != fs::TrackMode::audio; });
    return data || layout.sessions.size() > 1 ? BurnRoute::image : BurnRoute::audio_cue;
}

/// Makes the layout of the writer from the layout of an image.
cd::RawDiscLayout raw_layout_of(const fs::DiscLayout& layout, bool has_subchannel, std::vector<std::string>& notes) {
    cd::RawDiscLayout raw;
    raw.mcn = layout.catalog;
    for (const auto& session : layout.sessions) {
        cd::RawSession out;
        out.disc_type = session.disc_type;
        for (const auto& track : layout.tracks) {
            if (track.session != session.number) {
                continue;
            }
            cd::RawTrack t;
            t.form = form_of(track, session.disc_type);
            t.control = static_cast<u8>(track.control & 0x0FU);
            t.pregap = track.pregap;
            t.start = track.start;
            t.end = track.end;
            t.indexes = track.indexes;
            t.isrc = track.isrc;
            out.tracks.push_back(std::move(t));
        }
        raw.sessions.push_back(std::move(out));
    }
    if (!layout.cd_text.empty()) {
        notes.emplace_back("The CD-TEXT of the image is not written.");
    }
    if (has_subchannel) {
        notes.emplace_back("The sub-channel of the image is not written: the drive makes the P and Q channels.");
    }
    return raw;
}

/// Opens a disc image and checks its layout.
Result<ImageBurnInfo> read_burn_image(const std::filesystem::path& file) {
    auto opened = fs::open_disc_image(file);
    if (!opened.ok()) {
        return opened.error();
    }
    ImageBurnInfo info;
    info.file = file;
    info.format = fs::to_string(fs::detect_image_format(file));
    info.layout = opened.value()->layout();
    auto valid = cd::validate_raw_layout(raw_layout_of(info.layout, opened.value()->has_subchannel(), info.notes));
    if (!valid.ok()) {
        return valid.error();
    }
    return info;
}

/// Gives the name of the mode of a track for a table.
std::string burn_track_mode(const fs::ImageTrack& track, const fs::DiscLayout& layout) {
    const auto session = layout.session_index(track.session);
    const u8 disc_type = session ? layout.sessions[*session].disc_type : 0;
    switch (form_of(track, disc_type)) {
        case cd::SectorForm::audio: return "Audio";
        case cd::SectorForm::mode1: return "Mode 1";
        case cd::SectorForm::mode2_xa: return disc_type == 0x10 ? "Mode 2 (CD-i)" : "Mode 2 (XA)";
        case cd::SectorForm::mode2_formless: return "Mode 2";
    }
    return "Audio";
}

/// Verifies the data tracks of the disc in the drive against the image.
Result<DataVerify> verify_image_disc(cd::Drive& drive, fs::DiscImage& image, const std::function<void(f64)>& progress,
                                     const std::atomic<bool>* cancel) {
    const auto& layout = image.layout();
    s64 total = 0;
    for (const auto& track : layout.tracks) {
        total += track.mode == fs::TrackMode::audio ? 0 : track.end - track.start;
    }
    DataVerify verify;
    cd::Md5 image_md5;
    cd::Md5 disc_md5;
    std::vector<u8> raw(static_cast<usize>(kVerifyBlock) * kRawBytes);
    std::vector<u8> disc(static_cast<usize>(kVerifyBlock) * kUserBytes);
    s64 done = 0;
    for (const auto& track : layout.tracks) {
        if (track.mode == fs::TrackMode::audio) {
            continue;
        }
        for (s32 lba = track.start; lba < track.end;) {
            if (cancelled(cancel)) {
                return fail(ErrorCode::conflict, "The verification was cancelled");
            }
            if (progress && total > 0) {
                progress(static_cast<f64>(done) / static_cast<f64>(total));
            }
            const s32 count = std::min(kVerifyBlock, track.end - lba);
            const auto sectors = static_cast<usize>(count);
            auto from_image =
                image.read_raw(lba, static_cast<u32>(count), std::span<u8>(raw).first(sectors * kRawBytes));
            if (!from_image.ok()) {
                return from_image.error();
            }
            std::vector<bool> failed(sectors, false);
            if (!drive.read_data(lba, static_cast<u16>(count), std::span<u8>(disc).first(sectors * kUserBytes)).ok()) {
                for (usize i = 0; i < sectors; ++i) {
                    auto one = std::span<u8>(disc).subspan(i * kUserBytes, kUserBytes);
                    if (!drive.read_data(lba + static_cast<s32>(i), 1, one).ok()) {
                        std::fill(one.begin(), one.end(), u8{0});
                        failed[i] = true;
                    }
                }
            }
            for (usize i = 0; i < sectors; ++i) {
                const auto sector = std::span<const u8>(raw).subspan(i * kRawBytes, kRawBytes);
                const usize offset = user_data_offset(sector);
                if (offset == 0) {
                    continue;  // Mode 2 Form 2: READ (10) does not give these sectors.
                }
                const auto expected = sector.subspan(offset, kUserBytes);
                const auto got = std::span<const u8>(disc).subspan(i * kUserBytes, kUserBytes);
                ++verify.sectors;
                if (failed[i] || !std::equal(expected.begin(), expected.end(), got.begin())) {
                    ++verify.different_count;
                    verify.unreadable += failed[i] ? 1 : 0;
                    if (verify.different.size() < kMaxListed) {
                        verify.different.push_back(lba + static_cast<s32>(i));
                    }
                }
                image_md5.update(expected);
                disc_md5.update(got);
            }
            lba += count;
            done += count;
        }
    }
    verify.image_md5 = image_md5.finish_hex();
    verify.disc_md5 = disc_md5.finish_hex();
    if (progress) {
        progress(1.0);
    }
    return verify;
}

/// Opens a disc image and writes it once for each copy.
Result<ImageBurnReport> burn_image(cd::Drive& drive, const std::filesystem::path& file,
                                   const ImageBurnSettings& settings, const std::function<void(f64)>& progress,
                                   const NextDisc& next_disc, const std::atomic<bool>* cancel) {
    if (settings.copies < 1 || settings.copies > 99) {
        return fail(ErrorCode::invalid_argument, "The number of copies must be from 1 to 99");
    }
    auto opened = fs::open_disc_image(file);
    if (!opened.ok()) {
        return opened.error();
    }
    fs::DiscImage& image = *opened.value();
    ImageBurnReport report;
    report.format = fs::to_string(fs::detect_image_format(file));
    const auto layout = raw_layout_of(image.layout(), image.has_subchannel(), report.notes);
    auto valid = cd::validate_raw_layout(layout);
    if (!valid.ok()) {
        return valid.error();
    }
    report.sessions = static_cast<int>(layout.sessions.size());
    report.tracks = static_cast<int>(image.layout().tracks.size());
    report.sectors = layout.sessions.back().tracks.back().end;

    cd::ImageBurnOptions options;
    options.burn.write_kbps = settings.write_kbps;
    options.burn.test_write = settings.test_write;
    options.keep_open = settings.keep_open;
    const auto source = [&image](s32 first, std::span<u8> out) -> Result<void> {
        return image.read_raw(first, static_cast<u32>(out.size() / kRawBytes), out);
    };
    const f64 share = 1.0 / static_cast<f64>(settings.copies);
    const bool verify = settings.verify && !settings.test_write;
    const f64 write_share = verify ? 0.5 * share : share;
    for (int copy = 1; copy <= settings.copies; ++copy) {
        if (copy > 1) {
            (void)drive.eject(true);
            if (!next_disc || !next_disc(copy)) {
                report.stopped = true;
                return report;
            }
        }
        if (cancelled(cancel)) {
            return fail(ErrorCode::conflict, "The burn was cancelled");
        }
        const f64 base = share * static_cast<f64>(copy - 1);
        auto written = cd::write_image_disc(drive, layout, source, options, [&](f64 p) {
            if (progress) {
                progress(base + write_share * p);
            }
            return !cancelled(cancel);
        });
        if (!written.ok()) {
            return written.error().code == ErrorCode::conflict && cancelled(cancel)
                       ? fail(ErrorCode::conflict, "The burn was cancelled")
                       : Result<ImageBurnReport>(written.error());
        }
        ++report.copies;
        if (verify) {
            auto checked = verify_image_disc(
                drive, image,
                [&](f64 p) {
                    if (progress) {
                        progress(base + write_share + write_share * p);
                    }
                },
                cancel);
            if (!checked.ok()) {
                return checked.error();
            }
            report.verified.push_back(std::move(checked.value()));
        }
    }
    if (settings.eject_when_done) {
        (void)drive.eject(true);
    }
    if (progress) {
        progress(1.0);
    }
    return report;
}

/// Gives one line for an image burn.
std::string describe_image_burn(const ImageBurnReport& report, int asked, bool test_write) {
    return std::string(test_write ? "Simulated " : "Wrote ") + std::to_string(report.copies) + " of " +
           std::to_string(asked) + " disc(s): " + report.format + ", " + std::to_string(report.sessions) +
           (report.sessions == 1 ? " session, " : " sessions, ") + std::to_string(report.tracks) +
           (report.tracks == 1 ? " track, " : " tracks, ") + format_sector_time(report.sectors);
}

}  // namespace dc::dub
