// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include "deckcast/dub/cd_master.hpp"

#include "deckcast/dub/dsd_input.hpp"

#include <deckcast/base/path.hpp>
#include <deckcast/formats/cue.hpp>
#include <deckcast/formats/wav.hpp>
#include <deckcast/mastering/disc.hpp>
#include <deckcast/media/decoder.hpp>
#include <deckcast/media/encode_queue.hpp>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <span>
#include <system_error>
#include <utility>

namespace dc::dub {

namespace {

/// The frames that one decoder read gives.
constexpr usize kReadFrames = 16384;

/// The share of the progress that the decode takes; the mastering and the files take the rest.
constexpr f64 kDecodeShare = 0.2;

/// Compares two texts without case.
bool same_key(std::string_view a, std::string_view b) noexcept {
    return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin(), [](char x, char y) {
               return std::tolower(static_cast<unsigned char>(x)) == std::tolower(static_cast<unsigned char>(y));
           });
}

/// Gives the value of a tag, or an empty text.
std::string tag_value(const std::vector<std::pair<std::string, std::string>>& tags, std::string_view key) {
    for (const auto& [k, v] : tags) {
        if (same_key(k, key)) {
            return v;
        }
    }
    return {};
}

/// One decoded input: the audio and its tags.
struct Decoded {
    formats::PcmAudio audio;                                ///< 44.1 kHz stereo float.
    std::vector<std::pair<std::string, std::string>> tags;  ///< The tags of the file.
};

/// Decodes a file to 44.1 kHz stereo and keeps its tags. A DSD file goes through the DSD to PCM
/// converter of core, which keeps the exact start and end of the track.
Result<Decoded> decode(const std::filesystem::path& file, const std::atomic<bool>* cancel) {
    if (is_dsd_file(file)) {
        auto dsd = read_dsd_as_pcm(file, mastering::cd_sample_rate, cancel);
        if (!dsd.ok()) {
            return dsd.error();
        }
        return Decoded{std::move(dsd.value().audio), std::move(dsd.value().tags)};
    }
    media::DecoderOptions options;
    options.sample_rate = mastering::cd_sample_rate;
    options.channels = 2;
    auto decoder = media::Decoder::open(file, options);
    if (!decoder.ok()) {
        return decoder.error();
    }
    auto& d = *decoder.value();
    Decoded out;
    out.tags = d.info().tags;
    out.audio.sample_rate = d.sample_rate();
    out.audio.channels = d.channels();
    std::vector<f32> buffer(kReadFrames * out.audio.channels);
    for (;;) {
        if (cancel != nullptr && *cancel) {
            return fail(ErrorCode::conflict, "The CD master was cancelled");
        }
        auto n = d.read(buffer);
        if (!n.ok()) {
            return n.error();
        }
        if (n.value() == 0) {
            break;
        }
        const auto count = static_cast<std::ptrdiff_t>(n.value() * out.audio.channels);
        out.audio.samples.insert(out.audio.samples.end(), buffer.begin(), buffer.begin() + count);
    }
    return out;
}

/// Gives a number with one decimal.
std::string one_decimal(f64 v) {
    std::array<char, 32> text{};
    std::snprintf(text.data(), text.size(), "%.1f", v);
    return text.data();
}

/// Checks that a file can be written: it does not exist, or overwrite is set.
Result<void> check_new(const std::filesystem::path& file, bool overwrite) {
    std::error_code ec;
    if (!overwrite && std::filesystem::exists(file, ec)) {
        return fail(ErrorCode::conflict, "The file exists: " + path_to_utf8(file));
    }
    return {};
}

}  // namespace

/// Names the codes, peak extension, the gain and the decoder difference.
std::string hdcd_check_summary(const mastering::MasteringReport& report) {
    if (!report.hdcd) {
        return {};
    }
    const auto& h = *report.hdcd;
    std::string s = "HDCD: " + std::to_string(h.codes) + " codes";
    if (h.peak_extend) {
        s += ", peak extension";
    }
    if (h.max_gain_db < 0.0F) {
        s += ", gain down to " + one_decimal(static_cast<f64>(h.max_gain_db)) + " dB";
    }
    s += ", decoder difference " + one_decimal(h.rms_error_db) + " dBFS RMS, " + one_decimal(h.peak_error_db) +
         " dBFS peak";
    s += ", " + one_decimal(h.undecoded_lufs) + " LUFS without a decoder";
    if (!h.detected) {
        s += ", NOT DETECTED by the decoder";
    }
    if (h.decoder_errors > 0) {
        s += ", " + std::to_string(h.decoder_errors) + " bad codes";
    }
    if (h.clipped > 0) {
        s += ", " + std::to_string(h.clipped) + " clipped samples";
    }
    return s;
}

/// Decodes, masters, and writes the WAV files, the CUE sheet and the DDP fileset.
Result<CdMasterReport> master_cd(const CdMasterSettings& settings, const std::function<void(f64)>& progress,
                                 const std::atomic<bool>* cancel) {
    if (settings.inputs.empty() || settings.inputs.size() > 99) {
        return fail(ErrorCode::invalid_argument, "A CD master needs 1 to 99 audio files");
    }
    if (settings.output_dir.empty() || settings.pause_s < 0.0 || settings.pause_s > 60.0) {
        return fail(ErrorCode::invalid_argument, "A CD master needs an output folder and a pause of 0 to 60 s");
    }
    auto report_progress = [&](f64 value) {
        if (progress) {
            progress(std::clamp(value, 0.0, 1.0));
        }
    };
    auto cancelled = [cancel] { return cancel != nullptr && cancel->load(); };

    // Decode all files, and name the tracks from their tags.
    std::vector<formats::PcmAudio> audio;
    CdMasterReport report;
    std::string album = settings.album_title;
    std::string album_artist = settings.album_artist;
    for (usize i = 0; i < settings.inputs.size(); ++i) {
        auto decoded = decode(settings.inputs[i], cancel);
        if (!decoded.ok()) {
            return decoded.error();
        }
        auto& d = decoded.value();
        CdMasterTrack track;
        track.input = settings.inputs[i];
        track.title = tag_value(d.tags, "title");
        if (track.title.empty()) {
            track.title = path_to_utf8(settings.inputs[i].stem());
        }
        track.artist = tag_value(d.tags, "artist");
        track.seconds = static_cast<f64>(d.audio.frames()) / mastering::cd_sample_rate;
        if (i == 0 && album.empty()) {
            album = tag_value(d.tags, "album");
        }
        if (i == 0 && album_artist.empty()) {
            album_artist = tag_value(d.tags, "album_artist");
            if (album_artist.empty()) {
                album_artist = track.artist;
            }
        }
        report.tracks.push_back(std::move(track));
        audio.push_back(std::move(d.audio));
        report_progress(kDecodeShare * static_cast<f64>(i + 1) / static_cast<f64>(settings.inputs.size()));
    }

    // The disc data, to check the Red Book rules before the slow mastering.
    mastering::DiscInfo info;
    info.title = album;
    info.performer = album_artist;
    for (usize i = 0; i < report.tracks.size(); ++i) {
        mastering::DiscTrack t;
        t.title = report.tracks[i].title;
        t.performer = report.tracks[i].artist;
        t.pause_s = i == 0 ? 2.0 : settings.pause_s;
        info.tracks.push_back(std::move(t));
    }
    if (auto plan = mastering::disc_layout(audio, info); !plan.ok()) {
        return plan.error();
    }

    // The file names, checked before the mastering.
    for (usize i = 0; i < report.tracks.size(); ++i) {
        auto& t = report.tracks[i];
        const std::vector<std::pair<std::string, std::string>> tags{{"tracknumber", std::to_string(i + 1)},
                                                                    {"title", t.title}};
        auto name = media::expand_output_template("{tracknumber:2} {title}", tags, media::Codec::flac);
        if (!name.ok()) {
            return name.error();
        }
        t.output = settings.output_dir / name.value().replace_extension(".wav");
        if (auto ok = check_new(t.output, settings.overwrite); !ok.ok()) {
            return ok.error();
        }
    }
    report.cue = settings.output_dir / "album.cue";
    if (auto ok = check_new(report.cue, settings.overwrite); !ok.ok()) {
        return ok.error();
    }

    mastering::MasteringSettings chain;
    chain.target_lufs = settings.target_lufs;
    chain.cd_encoding = settings.encoding;
    const f64 master_share = settings.ddp_dir ? 0.6 : 0.7;
    auto mastered = mastering::master_album(audio, chain, &report.mastering, [&](f64 p) {
        report_progress(kDecodeShare + master_share * p);
        return !cancelled();
    });
    if (!mastered.ok()) {
        return mastered.error();
    }
    audio.clear();

    // The WAV files and the CUE sheet.
    std::error_code ec;
    std::filesystem::create_directories(settings.output_dir, ec);
    formats::CueSheet cue;
    cue.title = album;
    cue.performer = album_artist;
    for (usize i = 0; i < report.tracks.size(); ++i) {
        if (cancelled()) {
            return fail(ErrorCode::conflict, "The CD master was cancelled");
        }
        const auto& t = report.tracks[i];
        if (auto ok = formats::write_wav(t.output, mastered.value()[i], formats::SampleFormat::int16); !ok.ok()) {
            return ok.error();
        }
        formats::CueFile file;
        file.path = path_to_utf8(t.output.filename());
        formats::CueTrack track;
        track.number = static_cast<int>(i + 1);
        track.title = t.title;
        track.performer = t.artist;
        if (i > 0 && settings.pause_s > 0.0) {
            track.pregap = static_cast<u32>(std::lround(settings.pause_s * formats::cd_frames_per_second));
        }
        track.indexes.push_back(formats::CueIndex{1, 0, std::nullopt});
        file.tracks.push_back(std::move(track));
        cue.files.push_back(std::move(file));
        report_progress(kDecodeShare + master_share +
                        0.1 * static_cast<f64>(i + 1) / static_cast<f64>(report.tracks.size()));
    }
    if (settings.encoding == mastering::CdEncoding::hdcd) {
        cue.rems.push_back({"COMMENT", "HDCD"});
    }
    if (auto ok = formats::write_cue(report.cue, cue); !ok.ok()) {
        return ok.error();
    }

    if (settings.ddp_dir) {
        const f64 start = kDecodeShare + master_share + 0.1;
        auto ddp = mastering::export_ddp(*settings.ddp_dir, mastered.value(), info, {}, [&](f64 p) {
            report_progress(start + (1.0 - start) * p);
            return !cancelled();
        });
        if (!ddp.ok()) {
            return ddp.error();
        }
        report.ddp = settings.ddp_dir;
        report.clipped = ddp.value().clipped;
    }
    report_progress(1.0);
    return report;
}

}  // namespace dc::dub
