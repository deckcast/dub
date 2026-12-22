// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/dub/dvd_audio.hpp>

#include <deckcast/base/path.hpp>
#include <deckcast/dsp/dither.hpp>
#include <deckcast/dub/dvd_image.hpp>
#include <deckcast/fs/block_sink.hpp>
#include <deckcast/fs/iso_builder.hpp>
#include <deckcast/fs/volume_header.hpp>
#include <deckcast/media/decoder.hpp>

#include <algorithm>
#include <cmath>
#include <memory>
#include <system_error>

namespace dc::dub {
namespace {

/// The frames of one decoder read.
constexpr usize kReadFrames = 4096;
/// The sector size.
constexpr u64 kSector = 2048;
/// The parts of the progress: the count, the folder and the image.
constexpr f64 kCountPart = 0.25;
/// The end of the folder part of the progress.
constexpr f64 kFolderEnd = 0.85;

/// Opens a decoder that gives the format of a group.
Result<std::unique_ptr<media::Decoder>> open_decoder(const std::filesystem::path& file,
                                                     const dvd::DvdAudioFormat& format) {
    media::DecoderOptions options;
    options.sample_rate = format.sample_rate;
    options.channels = static_cast<u16>(format.channels);
    auto decoder = media::Decoder::open(file, options);
    if (!decoder.ok()) {
        return fail(decoder.error().code, "\"" + path_to_utf8(file.filename()) + "\": " + decoder.error().message);
    }
    return decoder;
}

/// Decodes a whole file and counts its frames.
Result<u64> count_frames(const std::filesystem::path& file, const dvd::DvdAudioFormat& format,
                         const std::atomic<bool>* cancel) {
    auto decoder = open_decoder(file, format);
    if (!decoder.ok()) {
        return decoder.error();
    }
    std::vector<f32> buffer(kReadFrames * format.channels);
    u64 frames = 0;
    for (;;) {
        if (cancel != nullptr && cancel->load()) {
            return fail(ErrorCode::conflict, "The DVD-Audio job was cancelled.");
        }
        auto n = decoder.value()->read(buffer);
        if (!n.ok()) {
            return n.error();
        }
        if (n.value() == 0) {
            return frames;
        }
        frames += n.value();
    }
}

/// Gives the samples of the tracks to the writer of core: it decodes one track after the other, and dithers each
/// group to its bits.
class TrackFeeder {
public:
    /// Uses the groups.
    explicit TrackFeeder(const std::vector<DvdAudioGroupInput>& groups) : groups_(groups) {}

    /// Fills out with the next frames of a track. A track that ends early gets silence.
    Result<void> read(usize group, usize track, std::span<s32> out) {
        const auto& format = groups_[group].format;
        if (!decoder_ || group != group_ || track != track_) {
            auto d = open_decoder(groups_[group].tracks[track].file, format);
            if (!d.ok()) {
                return d.error();
            }
            decoder_ = std::move(d).value();
            if (group != group_ || !dither_) {
                dither_ = std::make_unique<dsp::Dither>(static_cast<int>(format.bits));
            }
            group_ = group;
            track_ = track;
        }
        buffer_.assign(out.size(), 0.0F);
        usize done = 0;
        while (done < buffer_.size()) {
            auto n = decoder_->read(std::span<f32>(buffer_).subspan(done));
            if (!n.ok()) {
                return n.error();
            }
            if (n.value() == 0) {
                break;
            }
            done += static_cast<usize>(n.value()) * format.channels;
        }
        dither_->process(buffer_, format.channels);
        const f64 scale = std::ldexp(1.0, static_cast<int>(format.bits) - 1);
        const f64 top = scale - 1.0;
        for (usize i = 0; i < out.size(); ++i) {
            f64 v = std::round(static_cast<f64>(buffer_[i]) * scale);
            if (v > top || v < -scale) {
                ++clipped_;
                v = std::clamp(v, -scale, top);
            }
            out[i] = static_cast<s32>(v);
        }
        return {};
    }

    /// Gives the samples that were clipped.
    [[nodiscard]] u64 clipped() const noexcept { return clipped_; }

private:
    const std::vector<DvdAudioGroupInput>& groups_;  ///< The groups.
    std::unique_ptr<media::Decoder> decoder_;        ///< The decoder of the current track.
    std::unique_ptr<dsp::Dither> dither_;            ///< The dither of the current group.
    usize group_{0};                                 ///< The current group.
    usize track_{0};                                 ///< The current track.
    std::vector<f32> buffer_;                        ///< The decoded samples of one read.
    u64 clipped_{0};                                 ///< The clipped samples.
};

/// Builds the image: AUDIO_TS with its files in disc order, then an empty VIDEO_TS. It plans the image first, writes
/// AUDIO_PP.IFO again with its place, then writes the image.
Result<void> build_image(const std::vector<dvd::DvdAudioGroup>& groups, const DvdAudioSettings& settings,
                         DvdAudioReport& report, const std::function<void(f64)>& progress,
                         const std::atomic<bool>* cancel) {
    fs::IsoBuilder builder;
    const fs::DateTime date = fs::now_local();
    if (auto ok = builder.add_folder("/AUDIO_TS", date); !ok.ok()) {
        return ok;
    }
    if (auto ok = builder.add_folder("/VIDEO_TS", date); !ok.ok()) {
        return ok;
    }
    const u64 total = std::max<u64>(1, report.folder.sectors * kSector);
    auto done = std::make_shared<u64>(0);
    for (const auto& f : report.folder.files) {
        const fs::FileReader read = fs::file_reader(report.audio_ts / f.name);
        /// Reads the file, counts the bytes for the progress and checks the cancel flag.
        fs::FileReader counted = [read, done, total, progress, cancel](u64 offset, std::span<u8> out) -> Result<void> {
            if (cancel != nullptr && cancel->load()) {
                return fail(ErrorCode::conflict, "The DVD-Audio job was cancelled.");
            }
            if (auto ok = read(offset, out); !ok.ok()) {
                return ok;
            }
            *done += out.size();
            if (progress) {
                progress(kFolderEnd + (1.0 - kFolderEnd) * static_cast<f64>(*done) / static_cast<f64>(total));
            }
            return {};
        };
        if (auto ok = builder.add_file("/AUDIO_TS/" + f.name, f.sectors * kSector, date, counted); !ok.ok()) {
            return ok;
        }
    }
    fs::IsoBuildOptions build;
    build.header = fs::default_header("DeckCast Dub",
                                      dvd_volume_label(settings.label.empty() ? "DVD_AUDIO" : settings.label), date);
    build.level = 1;
    build.joliet = false;
    build.udf = fs::UdfRevision::r1_02;
    build.data_align = 16;
    auto plan = builder.plan(build);
    if (!plan.ok()) {
        return plan.error();
    }
    const u64 capacity = dvd::disc_sectors(dvd::DiscSize::dvd5);
    if (plan.value().blocks > capacity) {
        return fail(ErrorCode::invalid_argument, "The image needs " + std::to_string(plan.value().blocks) +
                                                     " sectors, more than a single-layer DVD holds (" +
                                                     std::to_string(capacity) + ")");
    }
    report.first_sector = plan.value().file_blocks.front().block;
    if (auto ok = dvd::write_audio_pp(report.audio_ts, groups, report.folder, report.first_sector); !ok.ok()) {
        return ok;
    }
    auto sink = fs::FileSink::create(*settings.iso, static_cast<u32>(kSector));
    if (!sink.ok()) {
        return sink.error();
    }
    auto built = builder.build(*sink.value(), build);
    sink.value().reset();
    if (!built.ok()) {
        std::error_code ec;
        std::filesystem::remove(*settings.iso, ec);
        return built.error();
    }
    report.iso = settings.iso;
    report.iso_sectors = built.value().blocks;
    return {};
}

}  // namespace

/// Opens the file and maps its rate and channels to a DVD-Audio format.
Result<dvd::DvdAudioFormat> suggest_dvd_audio_format(const std::filesystem::path& file) {
    auto decoder = media::Decoder::open(file);
    if (!decoder.ok()) {
        return decoder.error();
    }
    const auto& info = decoder.value()->info();
    dvd::DvdAudioFormat format;
    format.bits = 24;
    format.channels = info.channels == 1 ? 1 : 2;
    format.sample_rate = info.sample_rate;
    if (dvd::dvd_audio_rate_code(format.sample_rate) == 15) {
        format.sample_rate = info.sample_rate % 11'025 == 0 ? 44'100 : 48'000;
    }
    return format;
}

/// Counts the samples of each track, writes AUDIO_TS with the decoded samples, then builds the image when asked.
Result<DvdAudioReport> make_dvd_audio(const std::vector<DvdAudioGroupInput>& groups, const DvdAudioSettings& settings,
                                      const std::function<void(f64)>& progress, const std::atomic<bool>* cancel) {
    DvdAudioReport report;
    report.audio_ts = settings.output_dir / "AUDIO_TS";
    std::error_code ec;
    if (!settings.overwrite) {
        if (std::filesystem::exists(report.audio_ts, ec)) {
            return fail(ErrorCode::conflict, path_to_utf8(report.audio_ts) + " exists.");
        }
        if (settings.iso && std::filesystem::exists(*settings.iso, ec)) {
            return fail(ErrorCode::conflict, path_to_utf8(*settings.iso) + " exists.");
        }
    }
    std::vector<dvd::DvdAudioGroup> plan;
    usize files = 0;
    for (const auto& g : groups) {
        files += g.tracks.size();
    }
    usize counted = 0;
    for (const auto& g : groups) {
        dvd::DvdAudioGroup group{g.format, {}};
        if (!dvd::is_valid_dvd_audio_format(g.format)) {
            return fail(ErrorCode::invalid_argument, "A group has a format that DVD-Audio LPCM cannot hold.");
        }
        for (const auto& t : g.tracks) {
            auto n = count_frames(t.file, g.format, cancel);
            if (!n.ok()) {
                return n.error();
            }
            group.tracks.push_back({n.value(), t.title});
            ++counted;
            if (progress) {
                progress(kCountPart * static_cast<f64>(counted) / static_cast<f64>(std::max<usize>(1, files)));
            }
        }
        plan.push_back(std::move(group));
    }
    if (settings.overwrite) {
        std::filesystem::remove_all(report.audio_ts, ec);
    }
    std::filesystem::create_directories(settings.output_dir / "VIDEO_TS", ec);
    TrackFeeder feeder(groups);
    /// Gives the decoded samples of a track to the writer.
    const dvd::DvdAudioReadFn read = [&feeder](usize group, usize track, std::span<s32> out) {
        return feeder.read(group, track, out);
    };
    /// Maps the samples done to the folder part of the progress.
    const dvd::DvdAudioProgressFn folder_progress = [&progress](u64 done, u64 total) {
        if (progress) {
            progress(kCountPart +
                     (kFolderEnd - kCountPart) * static_cast<f64>(done) / static_cast<f64>(std::max<u64>(1, total)));
        }
    };
    auto written = dvd::write_audio_ts(report.audio_ts, plan, read, 0, folder_progress, cancel);
    if (!written.ok()) {
        return written.error();
    }
    report.folder = std::move(written).value();
    report.clipped = feeder.clipped();
    if (settings.iso) {
        if (auto ok = build_image(plan, settings, report, progress, cancel); !ok.ok()) {
            return ok.error();
        }
    }
    if (progress) {
        progress(1.0);
    }
    return report;
}

}  // namespace dc::dub
