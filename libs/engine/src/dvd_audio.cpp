// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/dub/dvd_audio.hpp>

#include <deckcast/base/path.hpp>
#include <deckcast/dsp/biquad.hpp>
#include <deckcast/dsp/dither.hpp>
#include <deckcast/dub/dvd_image.hpp>
#include <deckcast/dvd/dvd_audio_channels.hpp>
#include <deckcast/fs/block_sink.hpp>
#include <deckcast/fs/iso_builder.hpp>
#include <deckcast/fs/volume_header.hpp>
#include <deckcast/media/decoder.hpp>

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <memory>
#include <system_error>
#include <utility>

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

/// How the decoded channels go into the channel groups of a format.
struct ChannelMap {
    u64 mask{0};               ///< The speakers that the decoder gives (0: the channel count of the format).
    std::vector<usize> order;  ///< For each channel of the format, its decoded channel (empty: the same order).
    usize ch1{0};              ///< The channels of group 1.
};

/// Gives the speaker flag of a DVD-Audio speaker. Ls and Rs use the side speakers when the file has side speakers
/// and no back speakers, else the back speakers.
u64 speaker_bit(dvd::Speaker speaker, u64 file_mask) noexcept {
    namespace bit = media::channel_bit;
    const bool side =
        (file_mask & (bit::side_left | bit::side_right)) != 0 && (file_mask & (bit::back_left | bit::back_right)) == 0;
    switch (speaker) {
        case dvd::Speaker::left: return bit::front_left;
        case dvd::Speaker::right: return bit::front_right;
        case dvd::Speaker::centre: return bit::front_center;
        case dvd::Speaker::lfe: return bit::low_frequency;
        case dvd::Speaker::surround: return bit::back_center;
        case dvd::Speaker::left_surround: return side ? bit::side_left : bit::back_left;
        case dvd::Speaker::right_surround: return side ? bit::side_right : bit::back_right;
    }
    return 0;
}

/// Makes the channel map of a format for a file with the speakers file_mask. Mono and stereo keep the channel count.
ChannelMap make_channel_map(const dvd::DvdAudioFormat& format, u64 file_mask) {
    ChannelMap map;
    map.ch1 = format.channels;
    if (!format.assignment) {
        return map;
    }
    const auto a = dvd::channel_assignment(*format.assignment);
    if (!a) {
        return map;
    }
    std::vector<u64> bits;
    for (const auto& group : {a->group1, a->group2}) {
        for (const dvd::Speaker s : group) {
            bits.push_back(speaker_bit(s, file_mask));
            map.mask |= bits.back();
        }
    }
    map.ch1 = a->group1.size();
    // The decoder gives the speakers in the order of their bits.
    for (const u64 b : bits) {
        map.order.push_back(static_cast<usize>(std::popcount(map.mask & (b - 1))));
    }
    return map;
}

/// A decoder with the channel map of its format.
struct MappedDecoder {
    std::unique_ptr<media::Decoder> decoder;  ///< The decoder.
    ChannelMap map;                           ///< The map of its channels.
};

/// Opens a decoder that gives the format of a group: the rate of group 1, and the speakers of a surround format.
Result<MappedDecoder> open_decoder(const std::filesystem::path& file, const dvd::DvdAudioFormat& format) {
    MappedDecoder out;
    u64 file_mask = 0;
    if (format.assignment) {
        auto probe = media::Decoder::open(file);
        if (!probe.ok()) {
            return fail(probe.error().code, "\"" + path_to_utf8(file.filename()) + "\": " + probe.error().message);
        }
        file_mask = probe.value()->info().channel_mask;
    }
    out.map = make_channel_map(format, file_mask);
    media::DecoderOptions options;
    options.sample_rate = format.sample_rate;
    options.channels = static_cast<u16>(format.channels);
    options.channel_mask = out.map.mask;
    auto decoder = media::Decoder::open(file, options);
    if (!decoder.ok()) {
        return fail(decoder.error().code, "\"" + path_to_utf8(file.filename()) + "\": " + decoder.error().message);
    }
    out.decoder = std::move(decoder).value();
    return out;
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
    auto& d = *decoder.value().decoder;
    for (;;) {
        if (cancel != nullptr && cancel->load()) {
            return fail(ErrorCode::conflict, "The DVD-Audio job was cancelled.");
        }
        auto n = d.read(buffer);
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

    /// Fills out with the next frames of a track. A track that ends early gets silence. The decoded channels go into
    /// the order of the format, a half-rate group 2 is low-pass filtered, and each group is dithered to its bits.
    Result<void> read(usize group, usize track, std::span<s32> out) {
        const auto& format = groups_[group].format;
        const usize ch = format.channels;
        if (!decoder_.decoder || group != group_ || track != track_) {
            auto d = open_decoder(groups_[group].tracks[track].file, format);
            if (!d.ok()) {
                return d.error();
            }
            decoder_ = std::move(d).value();
            if (group != group_ || !dither1_) {
                start_group(format);
            }
            group_ = group;
            track_ = track;
        }
        decoded_.assign(out.size(), 0.0F);
        usize done = 0;
        while (done < decoded_.size()) {
            auto n = decoder_.decoder->read(std::span<f32>(decoded_).subspan(done));
            if (!n.ok()) {
                return n.error();
            }
            if (n.value() == 0) {
                break;
            }
            done += static_cast<usize>(n.value()) * ch;
        }
        const usize frames = out.size() / ch;
        const usize ch1 = decoder_.map.ch1;
        const usize ch2 = ch - ch1;
        const auto& order = decoder_.map.order;
        group1_.resize(frames * ch1);
        group2_.resize(frames * ch2);
        for (usize f = 0; f < frames; ++f) {
            for (usize c = 0; c < ch; ++c) {
                const f32 v = decoded_[f * ch + (order.empty() ? c : order[c])];
                if (c < ch1) {
                    group1_[f * ch1 + c] = v;
                } else {
                    group2_[f * ch2 + c - ch1] = v;
                }
            }
        }
        if (ch2 != 0) {
            for (auto& stage : lowpass_) {
                stage.process(group2_, ch2);
            }
            dither2_->process(group2_, ch2);
        }
        dither1_->process(group1_, ch1);
        const u32 bits2 = format.bits2 != 0 ? format.bits2 : format.bits;
        for (usize f = 0; f < frames; ++f) {
            for (usize c = 0; c < ch; ++c) {
                out[f * ch + c] =
                    c < ch1 ? quantize(group1_[f * ch1 + c], format.bits) : quantize(group2_[f * ch2 + c - ch1], bits2);
            }
        }
        return {};
    }

    /// Gives the samples that were clipped.
    [[nodiscard]] u64 clipped() const noexcept { return clipped_; }

private:
    /// Makes the dither of each group, and the low-pass filter of a half-rate group 2: an 8th-order Butterworth
    /// filter (four biquads) at 0.45 of the group 2 rate.
    void start_group(const dvd::DvdAudioFormat& format) {
        dither1_ = std::make_unique<dsp::Dither>(static_cast<int>(format.bits));
        dither2_ = std::make_unique<dsp::Dither>(static_cast<int>(format.bits2 != 0 ? format.bits2 : format.bits),
                                                 dsp::NoiseShaping::none, 2);
        lowpass_.clear();
        if (format.sample_rate2 != 0 && format.sample_rate2 != format.sample_rate) {
            constexpr std::array<f64, 4> kQ{0.50979558, 0.60134489, 0.89997622, 2.5629154};
            for (const f64 q : kQ) {
                lowpass_.emplace_back();
                lowpass_.back().set(
                    dsp::make_biquad(dsp::BiquadType::lowpass, format.sample_rate, 0.45 * format.sample_rate2, q));
            }
        }
    }

    /// Rounds a sample to the bits and counts a clip.
    s32 quantize(f32 sample, u32 bits) {
        const f64 scale = std::ldexp(1.0, static_cast<int>(bits) - 1);
        const f64 top = scale - 1.0;
        f64 v = std::round(static_cast<f64>(sample) * scale);
        if (v > top || v < -scale) {
            ++clipped_;
            v = std::clamp(v, -scale, top);
        }
        return static_cast<s32>(v);
    }

    const std::vector<DvdAudioGroupInput>& groups_;  ///< The groups.
    MappedDecoder decoder_;                          ///< The decoder of the current track.
    std::unique_ptr<dsp::Dither> dither1_;           ///< The dither of group 1 of the current group.
    std::unique_ptr<dsp::Dither> dither2_;           ///< The dither of group 2 of the current group.
    std::vector<dsp::Biquad> lowpass_;               ///< The low-pass filter of a half-rate group 2.
    usize group_{0};                                 ///< The current group.
    usize track_{0};                                 ///< The current track.
    std::vector<f32> decoded_;                       ///< The decoded samples of one read.
    std::vector<f32> group1_;                        ///< The samples of group 1 of one read.
    std::vector<f32> group2_;                        ///< The samples of group 2 of one read.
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

/// Gives the DVD-Audio speakers of a channel mask, or of a usual layout for the channel count when the mask is 0
/// (3: L R C, 4: L R Ls Rs, 5: L R C Ls Rs, 6: 5.1).
std::vector<dvd::Speaker> file_speakers(u64 mask, u16 channels) {
    namespace bit = media::channel_bit;
    if (mask == 0) {
        constexpr std::array<u64, 7> kUsual{0, 0, 0, 0x7, 0x33, 0x37, 0x3f};
        mask = channels < kUsual.size() ? kUsual[channels] : 0;
    }
    std::vector<dvd::Speaker> out;
    const std::array<std::pair<u64, dvd::Speaker>, 7> map{
        {{bit::front_left, dvd::Speaker::left},
         {bit::front_right, dvd::Speaker::right},
         {bit::front_center, dvd::Speaker::centre},
         {bit::low_frequency, dvd::Speaker::lfe},
         {bit::back_center, dvd::Speaker::surround},
         {bit::back_left | bit::side_left, dvd::Speaker::left_surround},
         {bit::back_right | bit::side_right, dvd::Speaker::right_surround}}};
    for (const auto& [bits, speaker] : map) {
        if ((mask & bits) != 0) {
            out.push_back(speaker);
        }
    }
    return out;
}

}  // namespace

/// Opens the file and maps its rate and channels to a DVD-Audio format. A file with more than two channels gets the
/// first channel assignment with its speakers, and the best group formats that fit in 9.6 Mbit/s.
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
    if (info.channels <= 2) {
        return format;
    }
    auto speakers = file_speakers(info.channel_mask, info.channels);
    std::ranges::sort(speakers);
    // The assignments with the front speakers (L, R, C) in group 1 come first, as on most discs.
    std::vector<dvd::ChannelAssignment> preferred;
    std::vector<dvd::ChannelAssignment> others;
    for (const auto& a : dvd::channel_assignments()) {
        const bool front = std::ranges::all_of(a.group1, [](dvd::Speaker s) { return s <= dvd::Speaker::centre; }) &&
                           std::ranges::none_of(a.group2, [](dvd::Speaker s) { return s <= dvd::Speaker::centre; });
        (front ? preferred : others).push_back(a);
    }
    preferred.insert(preferred.end(), others.begin(), others.end());
    const u32 base = format.sample_rate % 44'100 == 0 ? 44'100 : 48'000;
    for (const u32 rate : {format.sample_rate, base}) {
        // For each assignment, from the best to the smallest: both groups at 24 bits, group 2 at 16 bits, group 2 at
        // half rate, then 16 bits in both groups.
        const std::array<std::pair<u32, u32>, 5> group2{{{0, 0}, {0, 16}, {rate / 2, 0}, {rate / 2, 16}, {0, 0}}};
        for (const auto& a : preferred) {
            for (usize i = 0; i < group2.size(); ++i) {
                std::vector<dvd::Speaker> all(a.group1);
                all.insert(all.end(), a.group2.begin(), a.group2.end());
                std::ranges::sort(all);
                if (all != speakers) {
                    continue;
                }
                dvd::DvdAudioFormat f;
                f.sample_rate = rate;
                f.bits = i + 1 == group2.size() ? 16 : 24;
                f.channels = static_cast<u32>(all.size());
                f.assignment = a.code;
                f.sample_rate2 = group2[i].first;
                f.bits2 = group2[i].second;
                if (dvd::is_valid_dvd_audio_format(f)) {
                    return f;
                }
            }
        }
    }
    return format;  // No assignment has the speakers of the file: a stereo mix.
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
