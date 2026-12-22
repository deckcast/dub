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
#include <deckcast/formats/dsd.hpp>
#include <deckcast/fs/block_sink.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <memory>
#include <span>
#include <string>

#include "deckcast/dub/data_build.hpp"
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

/// The first frame and the end frame of each track of an area.
using TrackCuts = std::vector<std::pair<u64, u64>>;

/// Gives the cut of each track: from its start to the start of the next track, and for the last track to its end.
TrackCuts track_cuts(const sacd::Area& area) {
    TrackCuts cuts;
    for (usize i = 0; i < area.tracks.size(); ++i) {
        const u64 first = area.tracks[i].start;
        const u64 end =
            i + 1 < area.tracks.size() ? area.tracks[i + 1].start : area.tracks[i].start + area.tracks[i].length;
        cuts.emplace_back(first, std::max(first, end));
    }
    return cuts;
}

/// The part of a piece of a stream that belongs to one track.
struct CutPiece {
    usize track{0};      ///< The track.
    u64 offset{0};       ///< The first unit in the piece.
    u64 count{0};        ///< The units.
    bool starts{false};  ///< The part is the start of the track.
    bool ends{false};    ///< The part is the end of the track.
};

/// Follows the position in a stream (PCM samples or DSD bytes) that is cut into tracks, so that the writers of the
/// CD layer and of the audio DVD use the same cuts.
class CutCursor {
public:
    /// Uses the cuts in frames, and the units of the stream in one frame.
    CutCursor(TrackCuts cuts, u64 unit) : cuts_(std::move(cuts)), unit_(unit) {}

    /// Gives each part of the next count units that is in a track to fn, in order, and stops at the first error.
    template <class Fn>
    Result<void> feed(u64 count, Fn&& fn) {
        u64 i = 0;
        while (i < count && track_ < cuts_.size()) {
            const u64 first = cuts_[track_].first * unit_;
            const u64 end = cuts_[track_].second * unit_;
            const u64 at = pos_ + i;
            if (at < first) {
                i += std::min(count - i, first - at);
                continue;
            }
            const u64 n = std::min(count - i, end - at);
            if (auto r = fn(CutPiece{track_, i, n, at == first, at + n == end}); !r) {
                return r;
            }
            i += n;
            if (at + n == end) {
                ++track_;
            }
        }
        pos_ += count;
        return {};
    }

    /// Tells if all tracks are complete.
    [[nodiscard]] bool done() const noexcept { return track_ == cuts_.size(); }

private:
    TrackCuts cuts_;  ///< The first and the end frame of each track.
    u64 unit_;        ///< The units in one frame.
    usize track_{0};  ///< The current track.
    u64 pos_{0};      ///< The units before the next piece.
};

/// Writes the tracks of the CD layer as 16-bit WAV files while the DSD to PCM output comes in.
class CdTrackWriter {
public:
    /// Uses the cut of each track (first frame and end frame) and the file of each track.
    CdTrackWriter(TrackCuts cuts, std::vector<std::filesystem::path> files)
        : cursor_(std::move(cuts), kSectorSamples), files_(std::move(files)) {}

    /// Writes the interleaved stereo samples that follow the samples before, from the start of the area.
    Result<void> add(const std::vector<f32>& pcm) {
        return cursor_.feed(pcm.size() / 2, [&](const CutPiece& p) -> Result<void> {
            /// Writes the samples of one track, and opens and closes its file.
            if (p.starts) {
                auto w = WavWriter::create(files_[p.track]);
                if (!w) {
                    return w.error();
                }
                writer_ = std::make_unique<WavWriter>(std::move(w.value()));
            }
            buffer_.resize(static_cast<usize>(p.count) * 4);
            for (u64 k = 0; k < p.count; ++k) {
                for (u64 c = 0; c < 2; ++c) {
                    const f64 x =
                        static_cast<f64>(pcm[static_cast<usize>((p.offset + k) * 2 + c)]) * 32767.0 + noise_.next();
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
            if (p.ends) {
                auto r = writer_->finish();
                writer_.reset();
                return r;
            }
            return {};
        });
    }

    /// Tells if all tracks are written.
    [[nodiscard]] bool done() const noexcept { return cursor_.done(); }
    /// Gives the samples that the dither clipped.
    [[nodiscard]] u64 clipped() const noexcept { return clipped_; }

private:
    CutCursor cursor_;                          ///< The position in the area.
    std::vector<std::filesystem::path> files_;  ///< The file of each track.
    std::unique_ptr<WavWriter> writer_;         ///< The writer of the current track.
    std::vector<u8> buffer_;                    ///< The 16-bit samples of a part.
    DitherNoise noise_;                         ///< The dither.
    u64 clipped_{0};                            ///< The clipped samples.
};

/// Writes the tracks of an area as DSF files while the render of the area comes in.
class DsfTrackWriter {
public:
    /// Uses the cut of each track, and the file and the format (with the tag) of each track.
    DsfTrackWriter(TrackCuts cuts, std::vector<std::filesystem::path> files,
                   std::vector<formats::DsdFileFormat> formats)
        : cursor_(std::move(cuts), sacd::kFrameBytes), files_(std::move(files)), formats_(std::move(formats)) {}

    /// Writes the bytes of each channel that follow the bytes before, from the start of the area.
    Result<void> add(std::span<const std::vector<u8>> channels) {
        return cursor_.feed(channels.front().size(), [&](const CutPiece& p) -> Result<void> {
            /// Writes the bytes of one track, and opens and closes its file.
            if (p.starts) {
                auto w = formats::DsdFileWriter::create(files_[p.track], formats_[p.track]);
                if (!w) {
                    return w.error();
                }
                writer_ = std::make_unique<formats::DsdFileWriter>(std::move(w.value()));
            }
            spans_.clear();
            for (const auto& c : channels) {
                spans_.push_back(
                    std::span<const u8>(c).subspan(static_cast<usize>(p.offset), static_cast<usize>(p.count)));
            }
            if (auto r = writer_->write(spans_); !r) {
                return r;
            }
            if (p.ends) {
                auto r = writer_->finish();
                writer_.reset();
                return r;
            }
            return {};
        });
    }

    /// Tells if all tracks are written.
    [[nodiscard]] bool done() const noexcept { return cursor_.done(); }

private:
    CutCursor cursor_;                                ///< The position in the area.
    std::vector<std::filesystem::path> files_;        ///< The file of each track.
    std::vector<formats::DsdFileFormat> formats_;     ///< The format of each track.
    std::unique_ptr<formats::DsdFileWriter> writer_;  ///< The writer of the current track.
    std::vector<std::span<const u8>> spans_;          ///< The bytes of each channel of a part.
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
    const TrackCuts cuts = track_cuts(area);
    for (usize i = 0; i < cuts.size(); ++i) {
        if (cuts[i].second - cuts[i].first < kCdLayerMinTrackFrames) {
            return fail(ErrorCode::invalid_argument,
                        "Track " + std::to_string(i + 1) + " is shorter than 4 s; a CD track needs 4 s.");
        }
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

/// Gives "NN - Title.dsf" through safe_file_name().
std::string audio_dvd_track_name(usize number, const std::string& title) {
    char digits[24];
    std::snprintf(digits, sizeof digits, "%02zu", number);
    return safe_file_name(std::string(digits) + (title.empty() ? "" : " - " + title) + ".dsf");
}

/// Renders each area into DSF files, one for each track, then builds the image of the album folder.
Result<AudioDvdReport> write_sacd_audio_dvd(const sacd::Project& project, const sacd::Disc& disc,
                                            const AudioDvdSettings& settings, const sacd::RenderProgressFn& progress,
                                            const std::atomic<bool>* cancel) {
    if (!disc.stereo && !disc.multichannel) {
        return fail(ErrorCode::invalid_argument, "The disc has no area.");
    }
    if (auto r = check_disc(project, disc, false); !r) {
        return r.error();
    }
    const usize channel = disc.cd_text_channel < project.channels.size() ? disc.cd_text_channel : 0;
    const std::string album = sacd::text_of(project.texts, channel, sacd::TextType::title);
    const std::string album_artist = sacd::text_of(project.texts, channel, sacd::TextType::performer);
    std::string folder = safe_file_name(album);
    if (folder.empty()) {
        folder = disc.image_name.empty() ? "Album" : disc.image_name;
    }
    AudioDvdReport report;
    report.album_dir = settings.output_dir / path_from_utf8(folder);
    usize disc_number = 1;
    for (usize i = 0; i < project.discs.size(); ++i) {
        if (project.discs[i].id == disc.id) {
            disc_number = i + 1;
        }
    }
    std::string year;
    if (project.date.year != 0) {
        year = std::to_string(project.date.year);
    }

    /// One area to write: its files and the format of each file.
    struct Job {
        const sacd::Area* area;
        std::vector<std::filesystem::path>* files;
        std::vector<formats::DsdFileFormat> formats;
    };
    std::vector<Job> jobs;
    for (const auto& [area, name, files] :
         {std::tuple{disc.stereo ? &*disc.stereo : nullptr, "Stereo", &report.stereo},
          std::tuple{disc.multichannel ? &*disc.multichannel : nullptr, "Multichannel", &report.multichannel}}) {
        if (area == nullptr || area->tracks.empty()) {
            continue;
        }
        Job job{area, files, {}};
        for (usize i = 0; i < area->tracks.size(); ++i) {
            const auto& t = area->tracks[i];
            formats::DsdFileFormat f;
            f.kind = formats::DsdFileKind::dsf;
            f.sample_rate = sacd::kSacdDsdRate;
            f.channels = sacd::area_channels(area->kind);
            f.tag.title = sacd::text_of(t.texts, channel, sacd::TextType::title);
            f.tag.artist = sacd::text_of(t.texts, channel, sacd::TextType::performer);
            if (f.tag.artist.empty()) {
                f.tag.artist = album_artist;
            }
            f.tag.album = album;
            f.tag.album_artist = album_artist;
            f.tag.composer = sacd::text_of(t.texts, channel, sacd::TextType::composer);
            f.tag.isrc = t.isrc;
            f.tag.year = year;
            f.tag.track = static_cast<u32>(i + 1);
            f.tag.track_total = static_cast<u32>(area->tracks.size());
            if (project.discs.size() > 1) {
                f.tag.disc = static_cast<u32>(disc_number);
                f.tag.disc_total = static_cast<u32>(project.discs.size());
            }
            files->push_back(report.album_dir / name / path_from_utf8(audio_dvd_track_name(i + 1, f.tag.title)));
            if (auto r = check_new(files->back(), settings.overwrite); !r) {
                return r.error();
            }
            job.formats.push_back(std::move(f));
        }
        jobs.push_back(std::move(job));
    }
    if (jobs.empty()) {
        return fail(ErrorCode::invalid_argument, "The disc has no tracks.");
    }
    if (settings.iso) {
        if (auto r = check_new(*settings.iso, settings.overwrite); !r) {
            return r.error();
        }
    }

    const u64 steps = jobs.size() + (settings.iso ? 1 : 0);
    for (usize j = 0; j < jobs.size(); ++j) {
        auto& job = jobs[j];
        DsfTrackWriter writer(track_cuts(*job.area), *job.files, job.formats);
        const sacd::DsdSinkFn sink = [&writer](std::span<const std::vector<u8>> bytes) -> Result<void> {
            /// Gives the bytes of the area to the track writer.
            return writer.done() ? Result<void>{} : writer.add(bytes);
        };
        const sacd::RenderProgressFn step = [&progress, j, steps](u64 done, u64 total) {
            /// Gives the progress of all steps.
            if (progress) {
                progress(j * total + done, steps * total);
            }
        };
        auto render = sacd::render_area(*job.area, dsd_clip_reader(), sink, step, cancel);
        if (!render) {
            return render.error();
        }
        if (!writer.done()) {
            return fail(ErrorCode::internal, "The render of the area ended before its last track.");
        }
    }
    std::error_code ec;
    for (const auto* files : {&report.stereo, &report.multichannel}) {
        for (const auto& f : *files) {
            report.bytes += std::filesystem::file_size(f, ec);
        }
    }

    if (settings.iso) {
        DataBuildSettings build;
        build.sources = {report.album_dir};
        build.output = *settings.iso;
        build.label = disc.image_name.empty() ? "SACD_AUDIO" : disc.image_name;
        build.systems = FileSystems::iso9660_joliet_udf;
        build.iso_level = 3;
        build.overwrite = settings.overwrite;
        auto plan = plan_data_image(build);
        if (!plan) {
            return plan.error();
        }
        const u64 size = plan.value().sectors * 2048;
        if (size > kDvdDualLayerBytes) {
            return fail(ErrorCode::invalid_argument, "The audio DVD needs " + std::to_string(size / 1'000'000) +
                                                         " MB, more than a dual-layer DVD (8547 MB).");
        }
        const auto build_progress = [&progress, steps](f64 part) {
            /// Gives the progress of the last step.
            if (progress) {
                progress(static_cast<u64>((static_cast<f64>(steps - 1) + part) * 1000.0), steps * 1000);
            }
        };
        auto built = build_data_image(build, build_progress, cancel);
        if (!built) {
            return built.error();
        }
        report.iso = built.value().image;
        report.iso_bytes = built.value().sectors * 2048;
        report.dual_layer = report.iso_bytes > kDvdSingleLayerBytes;
    }
    return report;
}

}  // namespace dc::dub
