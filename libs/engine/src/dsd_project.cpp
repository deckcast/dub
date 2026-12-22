// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/base/path.hpp>
#include <deckcast/dsp/dst_encoder.hpp>
#include <deckcast/dub/dsd_project.hpp>
#include <deckcast/formats/dsd.hpp>
#include <deckcast/media/decoder.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <ctime>
#include <memory>
#include <system_error>
#include <utility>

namespace dc::dub {
namespace {

/// The frames of PCM that one decoder read gives.
constexpr usize kReadFrames = 8192;

/// Probes a PCM file through FFmpeg: its channels, rate and length in SACD frames.
std::optional<sacd::AudioProbe> probe_pcm(const std::string& file) {
    auto decoder = media::Decoder::open(path_from_utf8(file));
    if (!decoder.ok()) {
        return std::nullopt;
    }
    const auto& info = decoder.value()->info();
    sacd::AudioProbe p;
    p.dsd = false;
    p.channels = info.channels;
    p.sample_rate = info.sample_rate;
    p.frames = info.duration_s ? static_cast<u64>(std::floor(*info.duration_s * sacd::kFramesPerSecond)) : 0;
    return p;
}

/// Reads frames SACD frames of a PCM file from first_frame, at the rate of dsd_pcm_rate().
Result<sacd::PcmBlock> read_pcm(const std::string& file, u64 first_frame, u64 frames) {
    auto probe = media::Decoder::open(path_from_utf8(file));
    if (!probe.ok()) {
        return probe.error();
    }
    const u32 rate = dsd_pcm_rate(probe.value()->info().sample_rate);
    probe.value().reset();
    auto decoder = media::Decoder::open(path_from_utf8(file), media::DecoderOptions{rate, 0});
    if (!decoder.ok()) {
        return decoder.error();
    }
    auto& d = *decoder.value();
    sacd::PcmBlock block;
    block.sample_rate = d.sample_rate();
    block.channels = d.channels();
    const u64 per_frame = block.sample_rate / sacd::kFramesPerSecond;
    if (first_frame > 0) {
        if (auto r = d.seek(static_cast<s64>(first_frame * per_frame)); !r.ok()) {
            return r.error();
        }
    }
    const u64 want = frames * per_frame * block.channels;
    block.samples.reserve(want);
    std::vector<f32> buffer(kReadFrames * block.channels);
    while (block.samples.size() < want) {
        auto n = d.read(buffer);
        if (!n.ok()) {
            return n.error();
        }
        if (n.value() == 0) {
            break;
        }
        const usize count = std::min<usize>(n.value() * block.channels, want - block.samples.size());
        block.samples.insert(block.samples.end(), buffer.begin(), buffer.begin() + static_cast<std::ptrdiff_t>(count));
    }
    block.samples.resize(want, 0.0F);
    return block;
}

/// Gives the time of now as YYYYMMDDHHMMSS (UTC), for the master ID.
std::string now_stamp() {
    const std::time_t t = std::chrono::system_clock::to_time_t(std::chrono::system_clock::now());
    std::tm tm{};
#ifdef _WIN32
    gmtime_s(&tm, &t);
#else
    gmtime_r(&t, &tm);
#endif
    char buf[32];
    std::strftime(buf, sizeof buf, "%Y%m%d%H%M%S", &tm);
    return buf;
}

}  // namespace

/// Probes DSD files in core and other files through FFmpeg.
std::optional<sacd::AudioProbe> probe_dsd_audio(const std::string& file) {
    return sacd::probe_audio(file, probe_pcm);
}

/// Keeps a rate of the 44.1 kHz family that PCM to DSD takes, else picks 88.2 or 176.4 kHz.
u32 dsd_pcm_rate(u32 file_rate) noexcept {
    for (const u32 m : {1U, 2U, 4U, 8U}) {
        if (file_rate == 44'100 * m) {
            return file_rate;
        }
    }
    return file_rate > 96'000 ? 176'400 : 88'200;
}

/// Wraps read_pcm in a function object.
sacd::PcmReadFn dsd_pcm_reader() {
    return read_pcm;
}

/// Wraps read_clip of core with the PCM reader of Dub.
sacd::ClipReadFn dsd_clip_reader() {
    return [](const sacd::Clip& clip, u32 channels) {
        /// Reads one clip.
        return sacd::read_clip(clip, channels, read_pcm);
    };
}

/// Probes all files first, so that a bad file changes nothing, then adds a clip and a track for each.
Result<void> add_dsd_files(sacd::Project& project, sacd::Area& area, const std::vector<std::filesystem::path>& files) {
    std::vector<u64> lengths;
    for (const auto& f : files) {
        const auto probe = probe_dsd_audio(path_to_utf8(f));
        if (!probe) {
            return fail(ErrorCode::io, "Cannot open the audio file \"" + path_to_utf8(f) + "\".");
        }
        if (probe->frames == 0) {
            return fail(ErrorCode::invalid_argument, "The audio file \"" + path_to_utf8(f) + "\" has no length.");
        }
        lengths.push_back(probe->frames);
    }
    for (usize i = 0; i < files.size(); ++i) {
        sacd::add_clip(project, area, path_to_utf8(files[i]), 0, lengths[i]);
        sacd::set_text(area.tracks.back().texts, 0, sacd::TextType::title, path_to_utf8(files[i].stem()));
    }
    return {};
}

/// Runs the core check with the probe of Dub.
std::vector<sacd::Issue> check_dsd_project(const sacd::Project& project, sacd::CheckOptions options) {
    options.probe = probe_dsd_audio;
    return sacd::check_project(project, options);
}

/// Looks for the disc number.
sacd::Disc* find_dsd_disc(sacd::Project& project, u16 number) noexcept {
    const auto it = std::find_if(project.discs.begin(), project.discs.end(), [number](const sacd::Disc& d) {
        /// Compares the disc number.
        return d.number == number;
    });
    return it == project.discs.end() ? nullptr : &*it;
}

/// Gives the optional area of the disc as a pointer.
sacd::Area* dsd_area(sacd::Disc& disc, bool multichannel) noexcept {
    auto& area = multichannel ? disc.multichannel : disc.stereo;
    return area ? &*area : nullptr;
}

/// Puts the track and index markers in sample positions and adds the text and the master ID.
formats::DsdiffMetadata dsd_master_metadata(const sacd::Project& project, const sacd::Disc& disc,
                                            const sacd::Area& area) {
    const u64 frame_samples = formats::sacd_frame_samples(sacd::kSacdDsdRate);
    formats::DsdiffMetadata meta;
    for (usize i = 0; i < area.tracks.size(); ++i) {
        const auto& t = area.tracks[i];
        if (i == 0) {
            meta.markers.push_back({t.start * frame_samples, formats::DsdMarkType::program_start, 0, 0, {}});
        }
        meta.markers.push_back({t.start * frame_samples, formats::DsdMarkType::track_start, 0, 0,
                                sacd::text_of(t.texts, 0, sacd::TextType::title)});
        for (const u64 index : t.indexes) {
            meta.markers.push_back({index * frame_samples, formats::DsdMarkType::index, 0, 0, {}});
        }
    }
    meta.title = sacd::text_of(project.texts, 0, sacd::TextType::title);
    meta.artist = sacd::text_of(project.texts, 0, sacd::TextType::performer);
    const std::string base = !disc.image_name.empty()   ? disc.image_name
                             : !project.catalog.empty() ? project.catalog
                                                        : std::string("DUB");
    meta.master_id =
        base + "-D" + std::to_string(disc.number) + (sacd::is_multichannel(area.kind) ? "-MC-" : "-ST-") + now_stamp();
    return meta;
}

/// Writes the master with the default options: plain DSD.
Result<DsdMasterReport> write_dsd_master(const sacd::Project& project, const sacd::Disc& disc, const sacd::Area& area,
                                         const std::filesystem::path& file, const sacd::RenderProgressFn& progress,
                                         const std::atomic<bool>* cancel) {
    return write_dsd_master(project, disc, area, file, DsdMasterOptions{}, progress, cancel);
}

/// Checks the disc, then renders the area into a DSDIFF writer: plain DSD, or one DST frame for each SACD frame.
Result<DsdMasterReport> write_dsd_master(const sacd::Project& project, const sacd::Disc& disc, const sacd::Area& area,
                                         const std::filesystem::path& file, const DsdMasterOptions& options,
                                         const sacd::RenderProgressFn& progress, const std::atomic<bool>* cancel) {
    sacd::CheckOptions check;
    check.disc = disc.id;
    check.sync = false;
    for (const auto& issue : check_dsd_project(project, check)) {
        if (issue.severity == sacd::Severity::error) {
            return fail(ErrorCode::invalid_argument, "The project has errors. First: " + issue.message);
        }
    }
    const u32 channels = sacd::area_channels(area.kind);
    formats::DsdFileFormat format;
    format.kind = options.dst ? formats::DsdFileKind::dsdiff_dst : formats::DsdFileKind::dsdiff;
    format.sample_rate = sacd::kSacdDsdRate;
    format.channels = channels;
    auto writer = formats::DsdFileWriter::create(file, format);
    if (!writer.ok()) {
        return writer.error();
    }
    auto& w = writer.value();
    DsdMasterReport report;
    std::unique_ptr<dsp::DstEncoder> encoder;
    if (options.dst) {
        encoder = std::make_unique<dsp::DstEncoder>(channels);
    }
    std::vector<u8> frame;
    const sacd::DsdSinkFn sink = [&](std::span<const std::vector<u8>> bytes) -> Result<void> {
        /// Writes the bytes of a clip to the file, as they are or as DST frames.
        if (!encoder) {
            std::vector<std::span<const u8>> spans(bytes.begin(), bytes.end());
            return w.write(spans);
        }
        const usize size = bytes.front().size();
        if (size % sacd::kFrameBytes != 0) {
            return fail(ErrorCode::internal, "A clip of the render is not whole SACD frames.");
        }
        frame.resize(encoder->input_bytes());
        for (usize at = 0; at < size; at += sacd::kFrameBytes) {
            for (usize k = 0; k < sacd::kFrameBytes; ++k) {
                for (usize c = 0; c < channels; ++c) {
                    frame[k * channels + c] = bytes[c][at + k];
                }
            }
            auto coded = encoder->encode(frame);
            if (!coded) {
                return coded.error();
            }
            ++(encoder->last_frame().coded ? report.coded_frames : report.plain_frames);
            if (auto r = w.write_dst_frame(coded.value()); !r) {
                return r;
            }
        }
        return {};
    };
    auto render = sacd::render_area(area, dsd_clip_reader(), sink, progress, cancel);
    if (!render.ok()) {
        return render.error();
    }
    if (auto r = w.finish(dsd_master_metadata(project, disc, area)); !r.ok()) {
        return r.error();
    }
    report.render = render.value();
    std::error_code ec;
    report.bytes = std::filesystem::file_size(file, ec);
    return report;
}

}  // namespace dc::dub
