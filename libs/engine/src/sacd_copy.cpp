// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include "deckcast/dub/sacd_copy.hpp"

#include <deckcast/base/cancel.hpp>
#include <deckcast/dsp/dsd.hpp>
#include <deckcast/dsp/dst.hpp>
#include <deckcast/formats/dsd.hpp>
#include <deckcast/media/encode_queue.hpp>
#include <deckcast/media/encoder.hpp>

#include <algorithm>
#include <memory>
#include <optional>
#include <span>
#include <system_error>
#include <utility>

namespace dc::dub {

namespace {

/// The frames that one read gives: one second of audio.
constexpr u32 kChunkFrames = 75;

/// Gives a two-digit text of a number, for a date.
std::string two_digits(u32 v) {
    return (v < 10 ? "0" : "") + std::to_string(v);
}

/// Writes the frames of one track to its file. The format of the file decides what happens to each
/// frame: plain DSD goes to a DSD writer or to DSD to PCM; a DST frame goes to the DSDIFF DST writer.
class TrackSink {
public:
    /// Makes the writer of a track file.
    static Result<TrackSink> open(const SacdCopySettings& settings, const fs::SacdArea& area, bool dst,
                                  const std::filesystem::path& file,
                                  std::vector<std::pair<std::string, std::string>> tags) {
        TrackSink sink;
        sink.channels_ = area.channels;
        std::error_code ec;
        if (file.has_parent_path()) {
            std::filesystem::create_directories(file.parent_path(), ec);
        }
        if (settings.output == SacdOutput::flac) {
            auto converter = dsp::DsdToPcm::make(area.sample_rate, settings.pcm_rate, area.channels);
            if (!converter.ok()) {
                return converter.error();
            }
            sink.pcm_.emplace(std::move(converter).value());
            media::EncoderOptions options;
            options.codec = media::Codec::flac;
            options.sample_rate = settings.pcm_rate;
            options.channels = static_cast<u16>(area.channels);
            options.bits_per_sample = 24;
            options.compression_level = settings.compression_level;
            options.tags = std::move(tags);
            auto encoder = media::Encoder::create(file, options);
            if (!encoder.ok()) {
                return encoder.error();
            }
            sink.encoder_ = std::move(encoder).value();
            return sink;
        }
        formats::DsdFileFormat format;
        format.kind = settings.output == SacdOutput::dsf ? formats::DsdFileKind::dsf
                      : dst                              ? formats::DsdFileKind::dsdiff_dst
                                                         : formats::DsdFileKind::dsdiff;
        format.sample_rate = area.sample_rate;
        format.channels = area.channels;
        auto writer = formats::DsdFileWriter::create(file, format);
        if (!writer.ok()) {
            return writer.error();
        }
        sink.dsd_.emplace(std::move(writer).value());
        return sink;
    }

    /// Adds plain DSD frames: channels × 4704 bytes for each frame, interleaved byte by byte.
    Result<void> add_plain(std::span<const u8> interleaved) {
        const usize per_channel = interleaved.size() / channels_;
        buffers_.resize(channels_);
        for (usize c = 0; c < channels_; ++c) {
            buffers_[c].resize(per_channel);
            for (usize k = 0; k < per_channel; ++k) {
                buffers_[c][k] = interleaved[k * channels_ + c];
            }
        }
        std::vector<std::span<const u8>> spans(buffers_.begin(), buffers_.end());
        if (dsd_) {
            return dsd_->write(spans);
        }
        pcm_out_.clear();
        pcm_->process(spans, pcm_out_);
        return write_pcm();
    }

    /// Adds one DST frame as it is.
    Result<void> add_dst(std::span<const u8> frame) { return dsd_->write_dst_frame(frame); }

    /// Writes the end of the file. A DSDIFF file gets the metadata.
    Result<void> finish(const formats::DsdiffMetadata& metadata) {
        if (dsd_) {
            return dsd_->finish(metadata);
        }
        pcm_out_.clear();
        pcm_->finish(pcm_out_);
        if (auto ok = write_pcm(); !ok.ok()) {
            return ok;
        }
        return encoder_->finish();
    }

private:
    /// Limits the PCM samples to full scale and gives them to the encoder.
    Result<void> write_pcm() {
        for (auto& v : pcm_out_) {
            v = std::clamp(v, -1.0F, 1.0F);
        }
        return encoder_->write(pcm_out_);
    }

    usize channels_{2};
    std::optional<formats::DsdFileWriter> dsd_;
    std::optional<dsp::DsdToPcm> pcm_;
    std::unique_ptr<media::Encoder> encoder_;
    std::vector<std::vector<u8>> buffers_;
    std::vector<f32> pcm_out_;
};

/// Gives the plain DSD of a frame, or nothing for a DST-coded frame. A DST frame whose first bit is 0
/// holds plain DSD after its first byte.
std::optional<std::span<const u8>> plain_bytes(const fs::SacdFrame& f, usize frame_bytes) {
    std::span<const u8> bytes(f.bytes);
    if (f.dst) {
        if (bytes.empty() || (bytes[0] & 0x80U) != 0) {
            return std::nullopt;
        }
        bytes = bytes.subspan(1);
    }
    if (bytes.size() < frame_bytes) {
        return std::nullopt;
    }
    return bytes.first(frame_bytes);
}

/// Copies one track: reads its frames one second at a time and gives them to the sink. With keep_dst,
/// each DST frame goes to the sink as it is, and a missing DST frame is left out and counted. Else
/// each frame becomes plain DSD: a DST-coded frame through the decoder, and a missing frame or a
/// frame that does not decode becomes DSD silence and is counted.
Result<void> copy_track(fs::BlockSource& source, const fs::SacdDisc& disc, const fs::SacdArea& area, bool keep_dst,
                        dsp::DstDecoder& decoder, const fs::SacdTrack& track, TrackSink& sink, SacdTrackResult& result,
                        const std::function<void(int, f64)>& progress, const std::atomic<bool>* cancel) {
    const usize frame_bytes = area.frame_bytes();
    std::vector<u8> chunk;
    for (u32 done = 0; done < track.frames;) {
        if (is_cancelled(cancel)) {
            return fail(ErrorCode::conflict, "The copy was cancelled");
        }
        const u32 n = std::min(kChunkFrames, track.frames - done);
        const u32 first = track.start_frame + done;
        auto frames = fs::read_sacd_frames(source, disc, area, first, n);
        if (!frames.ok()) {
            return frames.error();
        }
        if (keep_dst) {
            u32 expected = first;
            for (const auto& f : frames.value()) {
                result.missing_frames += f.time - expected;
                if (auto ok = sink.add_dst(f.bytes); !ok.ok()) {
                    return ok;
                }
                expected = f.time + 1;
            }
            result.missing_frames += first + n - expected;
        } else {
            chunk.assign(static_cast<usize>(n) * frame_bytes, formats::kDsdSilence);
            std::vector<bool> present(n, false);
            for (const auto& f : frames.value()) {
                const usize at = static_cast<usize>(f.time - first);
                const auto target = std::span(chunk).subspan(at * frame_bytes, frame_bytes);
                if (const auto plain = plain_bytes(f, frame_bytes)) {
                    std::copy(plain->begin(), plain->end(), target.begin());
                } else if (!decoder.decode(f.bytes, target).ok()) {
                    ++result.bad_frames;
                }
                present[at] = true;
            }
            result.missing_frames += static_cast<u32>(std::count(present.begin(), present.end(), false));
            if (auto ok = sink.add_plain(chunk); !ok.ok()) {
                return ok;
            }
        }
        done += n;
        if (progress) {
            progress(static_cast<int>(track.number), static_cast<f64>(done) / track.frames);
        }
    }
    return {};
}

}  // namespace

/// Names each output format.
const char* to_string(SacdOutput output) noexcept {
    switch (output) {
        case SacdOutput::dsf: return "dsf";
        case SacdOutput::dsdiff: return "dsdiff";
        case SacdOutput::flac: return "flac";
    }
    return "dsf";
}

/// Takes the album text, else the disc text, and the text of each track.
AlbumMetadata sacd_album(const fs::SacdDisc& disc, const fs::SacdArea& area) {
    AlbumMetadata album = empty_album(1, static_cast<int>(area.tracks.size()));
    album.title = !disc.album.title.empty() ? disc.album.title : disc.disc.title;
    album.artist = !disc.album.artist.empty() ? disc.album.artist : disc.disc.artist;
    if (disc.year != 0) {
        album.date = std::to_string(disc.year);
        if (disc.month != 0) {
            album.date += "-" + two_digits(disc.month);
            if (disc.day != 0) {
                album.date += "-" + two_digits(disc.day);
            }
        }
    }
    album.disc_number = std::max(1, static_cast<int>(disc.sequence));
    album.disc_count = std::max(album.disc_number, static_cast<int>(disc.set_size));
    for (usize i = 0; i < area.tracks.size() && i < album.tracks.size(); ++i) {
        const auto& t = area.tracks[i];
        auto& m = album.tracks[i];
        m.number = static_cast<int>(t.number);
        m.title = t.text.title;
        m.artist = t.text.performer == album.artist ? std::string{} : t.text.performer;
        m.composer = t.text.composer;
        m.isrc = t.isrc;
    }
    return album;
}

/// Reads the image, plans the files, checks them, then copies each track.
Result<SacdCopyReport> copy_sacd(fs::BlockSource& source, const SacdCopySettings& settings,
                                 const std::function<void(int, f64)>& progress, const std::atomic<bool>* cancel) {
    if (settings.output == SacdOutput::flac && settings.pcm_rate != 88200 && settings.pcm_rate != 176400) {
        return fail(ErrorCode::invalid_argument, "The FLAC rate must be 88200 or 176400");
    }
    auto disc = fs::read_sacd(source);
    if (!disc.ok()) {
        return disc.error();
    }
    SacdCopyReport report;
    report.disc = std::move(disc).value();
    report.multichannel = settings.multichannel;
    const auto& chosen = settings.multichannel ? report.disc.multichannel : report.disc.stereo;
    if (!chosen) {
        return fail(ErrorCode::not_found,
                    settings.multichannel ? "The image has no multi-channel area" : "The image has no stereo area");
    }
    const fs::SacdArea& area = *chosen;
    report.dst = area.format == fs::SacdFrameFormat::dst;
    const bool keep_dst = report.dst && settings.output == SacdOutput::dsdiff;
    dsp::DstDecoder decoder(area.channels);
    for (const int n : settings.tracks) {
        if (n < 1 || static_cast<usize>(n) > area.tracks.size()) {
            return fail(ErrorCode::invalid_argument, "Track " + std::to_string(n) + " is not in the area");
        }
    }

    // The files of the selected tracks.
    const auto album = sacd_album(report.disc, area);
    const int total = static_cast<int>(area.tracks.size());
    const char* extension = settings.output == SacdOutput::dsf ? ".dsf" : ".dff";
    struct Planned {
        const fs::SacdTrack* track;
        std::filesystem::path file;
    };
    std::vector<Planned> planned;
    for (const auto& t : area.tracks) {
        const int number = static_cast<int>(t.number);
        if (!settings.tracks.empty() &&
            std::find(settings.tracks.begin(), settings.tracks.end(), number) == settings.tracks.end()) {
            continue;
        }
        auto relative =
            media::expand_output_template(settings.name_pattern, track_tags(album, number, total), media::Codec::flac);
        if (!relative.ok()) {
            return relative.error();
        }
        auto file = settings.output_dir / relative.value();
        if (settings.output != SacdOutput::flac) {
            file.replace_extension(extension);
        }
        if (!settings.overwrite && std::filesystem::exists(file)) {
            return fail(ErrorCode::conflict, "The file exists: " + file.string());
        }
        planned.push_back({&t, std::move(file)});
    }

    for (const auto& p : planned) {
        const auto& t = *p.track;
        const int number = static_cast<int>(t.number);
        SacdTrackResult result;
        result.number = number;
        result.output = p.file;
        result.frames = t.frames;
        auto sink = TrackSink::open(settings, area, keep_dst, p.file, track_tags(album, number, total));
        if (!sink.ok()) {
            return sink.error();
        }
        if (auto ok =
                copy_track(source, report.disc, area, keep_dst, decoder, t, sink.value(), result, progress, cancel);
            !ok.ok()) {
            return ok.error();
        }
        formats::DsdiffMetadata metadata;
        if (const auto* m = album.track(number); m != nullptr) {
            metadata.title = m->title;
            metadata.artist = m->artist.empty() ? album.artist : m->artist;
            formats::DsdMarker start;
            start.type = formats::DsdMarkType::track_start;
            start.text = m->title;
            metadata.markers.push_back(std::move(start));
        }
        if (auto ok = sink.value().finish(metadata); !ok.ok()) {
            return ok.error();
        }
        report.tracks.push_back(std::move(result));
    }
    return report;
}

/// Opens the file with 2-byte blocks, as all stored sector sizes are even, and reads the TOCs.
Result<fs::SacdDisc> read_sacd_file(const std::filesystem::path& image) {
    auto source = fs::FileSource::open(image, 2);
    if (!source.ok()) {
        return source.error();
    }
    return fs::read_sacd(*source.value());
}

/// Opens the file with 2-byte blocks, as all stored sector sizes are even.
Result<SacdCopyReport> copy_sacd_file(const std::filesystem::path& image, const SacdCopySettings& settings,
                                      const std::function<void(int, f64)>& progress, const std::atomic<bool>* cancel) {
    auto source = fs::FileSource::open(image, 2);
    if (!source.ok()) {
        return source.error();
    }
    return copy_sacd(*source.value(), settings, progress, cancel);
}

}  // namespace dc::dub
