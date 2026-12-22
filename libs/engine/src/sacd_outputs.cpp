// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include "deckcast/dub/sacd_outputs.hpp"

#include <deckcast/base/path.hpp>
#include <deckcast/cd/burn.hpp>
#include <deckcast/cd/cdtext.hpp>
#include <deckcast/cd/ddp.hpp>
#include <deckcast/dsp/dsd.hpp>
#include <deckcast/dsp/dst_encoder.hpp>
#include <deckcast/formats/cue.hpp>
#include <deckcast/fs/block_sink.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <memory>
#include <string>

#include "deckcast/dub/dsd_project.hpp"
#include "deckcast/dub/image_browse.hpp"
#include "deckcast/dub/wav_writer.hpp"

namespace dc::dub {
namespace {

/// The samples of one CD sector, which is one SACD frame.
constexpr u64 kSectorSamples = 588;
/// The SACD frames that the CD layer gives to the DSD to PCM converter at one time.
constexpr u64 kConvertFrames = 75;
/// The size of the header of the WAV files of the CD layer.
constexpr u64 kWavHeader = 44;

/// Checks that a file can be written: it does not exist, or overwrite is set.
Result<void> check_new(const std::filesystem::path& file, bool overwrite) {
    std::error_code ec;
    if (!overwrite && std::filesystem::exists(file, ec)) {
        return fail(ErrorCode::conflict, "The file exists: " + path_to_utf8(file));
    }
    return {};
}

/// Checks the disc with the probe of Dub, and fails on the first error.
Result<void> check_disc(const sacd::Project& project, const sacd::Disc& disc, bool sync) {
    sacd::CheckOptions options;
    options.disc = disc.id;
    options.sync = sync;
    for (const auto& issue : check_dsd_project(project, options)) {
        if (issue.severity == sacd::Severity::error) {
            return fail(ErrorCode::invalid_argument, "The project has errors. First: " + issue.message);
        }
    }
    return {};
}

/// Gives a coder that codes each frame with one DST encoder and counts the frames that stay plain.
sacd::FrameCoderFn dst_coder(u32 channels, SacdImageResult& result) {
    auto encoder = std::make_shared<dsp::DstEncoder>(channels);
    return [encoder, &result](std::span<const u8> frame, u32) -> Result<std::vector<u8>> {
        /// Codes the frame and counts it.
        auto coded = encoder->encode(frame);
        if (coded) {
            ++(encoder->last_frame().coded ? result.coded_frames : result.plain_frames);
        }
        return coded;
    };
}

/// Gives a small random number generator for the dither, so that the output is the same on each run.
class DitherNoise {
public:
    /// Gives TPDF noise of ±1 LSB: the difference of two uniform numbers in [0, 1).
    f64 next() noexcept { return uniform() - uniform(); }

private:
    /// Gives a uniform number in [0, 1) from xorshift64.
    f64 uniform() noexcept {
        state_ ^= state_ << 13U;
        state_ ^= state_ >> 7U;
        state_ ^= state_ << 17U;
        return static_cast<f64>(state_ >> 11U) * (1.0 / 9007199254740992.0);
    }

    u64 state_{0x9E3779B97F4A7C15ULL};  ///< The state.
};

/// The text of one CD track or of the album, from a text channel.
struct CdLayerText {
    std::string title;       ///< The title.
    std::string performer;   ///< The performer.
    std::string songwriter;  ///< The songwriter.
    std::string composer;    ///< The composer.
};

/// Gives the CD text of a list of text items in a channel.
CdLayerText cd_text_of(const sacd::Texts& texts, usize channel) {
    return {sacd::text_of(texts, channel, sacd::TextType::title),
            sacd::text_of(texts, channel, sacd::TextType::performer),
            sacd::text_of(texts, channel, sacd::TextType::songwriter),
            sacd::text_of(texts, channel, sacd::TextType::composer)};
}

/// Tells if a text is 13 digits, as a UPC or EAN.
bool is_upc(const std::string& text) noexcept {
    return text.size() == 13 && std::all_of(text.begin(), text.end(), [](char c) {
               /// Tells if the character is a digit.
               return c >= '0' && c <= '9';
           });
}

/// Writes the tracks of the CD layer as 16-bit WAV files while the DSD to PCM output comes in.
class CdTrackWriter {
public:
    /// Uses the cut of each track (first frame and end frame) and the file of each track.
    CdTrackWriter(std::vector<std::pair<u64, u64>> cuts, std::vector<std::filesystem::path> files)
        : cuts_(std::move(cuts)), files_(std::move(files)) {}

    /// Writes the interleaved stereo samples that follow the samples before, from the start of the area.
    Result<void> add(const std::vector<f32>& pcm) {
        const u64 count = pcm.size() / 2;
        u64 i = 0;
        while (i < count && track_ < cuts_.size()) {
            const u64 first = cuts_[track_].first * kSectorSamples;
            const u64 end = cuts_[track_].second * kSectorSamples;
            const u64 at = pos_ + i;
            if (at < first) {
                i += std::min(count - i, first - at);
                continue;
            }
            if (!writer_) {
                auto w = WavWriter::create(files_[track_]);
                if (!w) {
                    return w.error();
                }
                writer_ = std::make_unique<WavWriter>(std::move(w.value()));
            }
            const u64 n = std::min(count - i, end - at);
            buffer_.resize(static_cast<usize>(n) * 4);
            for (u64 k = 0; k < n; ++k) {
                for (u64 c = 0; c < 2; ++c) {
                    const f64 x = static_cast<f64>(pcm[static_cast<usize>((i + k) * 2 + c)]) * 32767.0 + noise_.next();
                    f64 r = std::round(x);
                    if (r > 32767.0 || r < -32768.0) {
                        ++clipped_;
                        r = std::clamp(r, -32768.0, 32767.0);
                    }
                    const auto v = static_cast<u16>(static_cast<s16>(r));
                    buffer_[static_cast<usize>(k * 4 + c * 2)] = static_cast<u8>(v);
                    buffer_[static_cast<usize>(k * 4 + c * 2 + 1)] = static_cast<u8>(v >> 8U);
                }
            }
            if (auto r = writer_->write(buffer_); !r) {
                return r.error();
            }
            i += n;
            if (at + n == end) {
                if (auto r = writer_->finish(); !r) {
                    return r.error();
                }
                writer_.reset();
                ++track_;
            }
        }
        pos_ += count;
        return {};
    }

    /// Tells if all tracks are written.
    [[nodiscard]] bool done() const noexcept { return track_ == cuts_.size(); }
    /// Gives the samples that the dither clipped.
    [[nodiscard]] u64 clipped() const noexcept { return clipped_; }

private:
    std::vector<std::pair<u64, u64>> cuts_;     ///< The first and the end frame of each track.
    std::vector<std::filesystem::path> files_;  ///< The file of each track.
    std::unique_ptr<WavWriter> writer_;         ///< The writer of the current track.
    std::vector<u8> buffer_;                    ///< The 16-bit samples of a part.
    DitherNoise noise_;                         ///< The dither.
    usize track_{0};                            ///< The current track.
    u64 pos_{0};                                ///< The samples before the current part.
    u64 clipped_{0};                            ///< The clipped samples.
};

/// Gives the audio of the WAV files one after the other, without their headers, as a source of write_ddp().
class WavChainSource {
public:
    /// Reads the files in order.
    explicit WavChainSource(std::vector<std::filesystem::path> files) : files_(std::move(files)) {}

    /// Fills the bytes from the files.
    Result<void> operator()(std::span<u8> out) {
        usize done = 0;
        while (done < out.size()) {
            if (!in_ || in_->peek() == std::char_traits<char>::eof()) {
                if (next_ >= files_.size()) {
                    return fail(ErrorCode::io, "The CD layer files end before the DDP fileset.");
                }
                in_ = std::make_shared<std::ifstream>(files_[next_++], std::ios::binary);
                in_->seekg(static_cast<std::streamoff>(kWavHeader));
                if (!*in_) {
                    return fail(ErrorCode::io, "Cannot read " + path_to_utf8(files_[next_ - 1]));
                }
                continue;
            }
            in_->read(reinterpret_cast<char*>(out.data() + done), static_cast<std::streamsize>(out.size() - done));
            done += static_cast<usize>(in_->gcount());
        }
        return {};
    }

private:
    std::vector<std::filesystem::path> files_;  ///< The WAV files.
    std::shared_ptr<std::ifstream> in_;         ///< The open file.
    usize next_{0};                             ///< The next file.
};

}  // namespace

/// Writes the image to a part file through the image writer of core, with a DST coder for each DST area.
Result<SacdImageResult> write_sacd_disc_image(const sacd::Project& project, const sacd::Disc& disc,
                                              const std::filesystem::path& file, const SacdImageSettings& settings,
                                              const sacd::RenderProgressFn& progress, const std::atomic<bool>* cancel) {
    if (auto r = check_disc(project, disc, true); !r) {
        return r.error();
    }
    SacdImageResult result;
    sacd::ImageOptions options;
    if (settings.dst_stereo && disc.stereo) {
        options.stereo_dst = dst_coder(sacd::area_channels(disc.stereo->kind), result);
    }
    if (settings.dst_multichannel && disc.multichannel) {
        options.multichannel_dst = dst_coder(sacd::area_channels(disc.multichannel->kind), result);
    }
    std::filesystem::path part = file;
    part += ".part";
    {
        auto sink = fs::FileSink::create(part, sacd::kImageSector);
        if (!sink) {
            return sink.error();
        }
        auto image = sacd::write_sacd_image(project, disc, dsd_clip_reader(), *sink.value(), options, progress, cancel);
        if (!image) {
            sink.value().reset();
            std::error_code ec;
            std::filesystem::remove(part, ec);
            return image.error();
        }
        result.image = image.value();
    }
    std::error_code ec;
    std::filesystem::rename(part, file, ec);
    if (ec) {
        std::filesystem::remove(part, ec);
        return fail(ErrorCode::io, "Cannot name the SACD image " + path_to_utf8(file));
    }
    result.bytes = std::filesystem::file_size(file, ec);
    return result;
}

/// Renders the stereo area through DSD to PCM into one WAV file for each track, then writes the CUE sheet and the
/// DDP fileset.
Result<CdLayerReport> write_sacd_cd_layer(const sacd::Project& project, const sacd::Disc& disc,
                                          const CdLayerSettings& settings, const sacd::RenderProgressFn& progress,
                                          const std::atomic<bool>* cancel) {
    if (!disc.stereo) {
        return fail(ErrorCode::invalid_argument, "The CD layer needs a stereo area.");
    }
    const sacd::Area& area = *disc.stereo;
    if (area.tracks.empty() || area.tracks.size() > kCdLayerMaxTracks) {
        return fail(ErrorCode::invalid_argument, "The CD layer needs 1 to 99 tracks.");
    }
    if (auto r = check_disc(project, disc, false); !r) {
        return r.error();
    }
    std::vector<std::pair<u64, u64>> cuts;
    for (usize i = 0; i < area.tracks.size(); ++i) {
        const u64 first = area.tracks[i].start;
        const u64 end =
            i + 1 < area.tracks.size() ? area.tracks[i + 1].start : area.tracks[i].start + area.tracks[i].length;
        if (end - first < kCdLayerMinTrackFrames) {
            return fail(ErrorCode::invalid_argument,
                        "Track " + std::to_string(i + 1) + " is shorter than 4 s; a CD track needs 4 s.");
        }
        cuts.emplace_back(first, end);
    }
    if (cuts.back().second - cuts.front().first > kCdLayerMaxFrames) {
        return fail(ErrorCode::invalid_argument, "The stereo area is longer than 79:59:74, the most for a CD.");
    }

    const usize channel = disc.cd_text_channel < project.channels.size() ? disc.cd_text_channel : 0;
    const CdLayerText album = cd_text_of(project.texts, channel);
    std::string upc = is_upc(disc.catalog) ? disc.catalog : (is_upc(project.catalog) ? project.catalog : "");
    CdLayerReport report;
    std::vector<CdLayerText> texts;
    for (usize i = 0; i < area.tracks.size(); ++i) {
        texts.push_back(cd_text_of(area.tracks[i].texts, channel));
        char number[24];
        std::snprintf(number, sizeof number, "%02zu", i + 1);
        const std::string name =
            std::string(number) + (texts.back().title.empty() ? "" : " " + texts.back().title) + ".wav";
        report.tracks.push_back(settings.output_dir / path_from_utf8(safe_file_name(name)));
        if (auto r = check_new(report.tracks.back(), settings.overwrite); !r) {
            return r.error();
        }
    }
    report.cue = settings.output_dir / "album.cue";
    if (auto r = check_new(report.cue, settings.overwrite); !r) {
        return r.error();
    }
    std::error_code ec;
    std::filesystem::create_directories(settings.output_dir, ec);

    auto conv = dsp::DsdToPcm::make(sacd::kSacdDsdRate, 44'100, 2);
    if (!conv) {
        return conv.error();
    }
    CdTrackWriter writer(cuts, report.tracks);
    std::vector<f32> pcm;
    const sacd::DsdSinkFn sink = [&](std::span<const std::vector<u8>> bytes) -> Result<void> {
        /// Converts the clip one second at a time and gives the samples to the track writer.
        const u64 frames = bytes[0].size() / sacd::kFrameBytes;
        for (u64 f = 0; f < frames && !writer.done(); f += kConvertFrames) {
            const u64 n = std::min(kConvertFrames, frames - f);
            const auto at = static_cast<usize>(f * sacd::kFrameBytes);
            const auto size = static_cast<usize>(n * sacd::kFrameBytes);
            const std::array<std::span<const u8>, 2> part{std::span<const u8>(bytes[0]).subspan(at, size),
                                                          std::span<const u8>(bytes[1]).subspan(at, size)};
            pcm.clear();
            conv.value().process(part, pcm);
            if (auto r = writer.add(pcm); !r) {
                return r;
            }
        }
        return {};
    };
    auto render = sacd::render_area(area, dsd_clip_reader(), sink, progress, cancel);
    if (!render) {
        return render.error();
    }
    if (!writer.done()) {
        pcm.clear();
        conv.value().finish(pcm);
        if (auto r = writer.add(pcm); !r) {
            return r.error();
        }
    }
    if (!writer.done()) {
        return fail(ErrorCode::internal, "The DSD to PCM converter gave too few samples for the CD layer.");
    }
    report.clipped = writer.clipped();
    report.sectors = cuts.back().second - cuts.front().first;

    formats::CueSheet cue;
    cue.catalog = upc;
    cue.title = album.title;
    cue.performer = album.performer;
    cue.songwriter = album.songwriter;
    for (usize i = 0; i < area.tracks.size(); ++i) {
        formats::CueFile f;
        f.path = path_to_utf8(report.tracks[i].filename());
        formats::CueTrack t;
        t.number = static_cast<int>(i + 1);
        t.title = texts[i].title;
        t.performer = texts[i].performer;
        t.songwriter = texts[i].songwriter;
        t.isrc = area.tracks[i].isrc;
        t.indexes.push_back(formats::CueIndex{1, 0, std::nullopt});
        f.tracks.push_back(std::move(t));
        cue.files.push_back(std::move(f));
    }
    if (auto r = formats::write_cue(report.cue, cue); !r) {
        return r.error();
    }

    if (settings.ddp_dir) {
        cd::DiscLayout layout;
        layout.mcn = upc;
        bool any_text = !album.title.empty() || !album.performer.empty();
        cd::CdTextBlock block;
        block.language = project.channels.empty() || project.channels[channel].language == "en" ? 0x09 : 0x00;
        block.album.title = album.title;
        block.album.performer = album.performer;
        block.album.songwriter = album.songwriter;
        block.album.composer = album.composer;
        for (usize i = 0; i < area.tracks.size(); ++i) {
            cd::BurnTrack t;
            t.sectors = static_cast<s32>(cuts[i].second - cuts[i].first);
            t.isrc = area.tracks[i].isrc;
            layout.tracks.push_back(std::move(t));
            cd::CdTextEntry e;
            e.title = texts[i].title;
            e.performer = texts[i].performer;
            e.songwriter = texts[i].songwriter;
            e.composer = texts[i].composer;
            any_text = any_text || !e.title.empty() || !e.performer.empty();
            block.tracks.push_back(std::move(e));
        }
        if (any_text) {
            layout.cd_text = cd::CdText{{std::move(block)}, 0};
        }
        cd::DdpWriteOptions options;
        options.master_id = disc.image_name.empty() ? "DECKCAST" : disc.image_name;
        WavChainSource source(report.tracks);
        const cd::BurnSource read = [&source](std::span<u8> out) {
            /// Reads the next bytes of the WAV files.
            return source(out);
        };
        const cd::BurnProgress keep_going = [cancel](f64) {
            /// Stops the write when the job is cancelled.
            return cancel == nullptr || !cancel->load();
        };
        if (auto r = cd::write_ddp(*settings.ddp_dir, layout, read, options, keep_going); !r) {
            return r.error();
        }
        report.ddp = settings.ddp_dir;
    }
    return report;
}

}  // namespace dc::dub
