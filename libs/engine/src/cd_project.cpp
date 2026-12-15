// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/base/path.hpp>
#include <deckcast/dub/cd_project.hpp>
#include <deckcast/dub/dsd_input.hpp>
#include <deckcast/formats/cue.hpp>
#include <deckcast/mastering/disc.hpp>
#include <deckcast/mastering/timeline_project.hpp>
#include <deckcast/media/decoder.hpp>

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <string>
#include <system_error>
#include <utility>

namespace dc::dub {

namespace {

/// The frames that one decoder read gives.
constexpr usize kReadFrames = 4096;

/// Compares two tag keys without letter case.
bool same_key(std::string_view a, std::string_view b) noexcept {
    return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin(), [](char x, char y) {
               return std::tolower(static_cast<unsigned char>(x)) == std::tolower(static_cast<unsigned char>(y));
           });
}

/// Gives the value of a tag, or empty.
std::string tag_value(const std::vector<std::pair<std::string, std::string>>& tags, std::string_view key) {
    for (const auto& [k, v] : tags) {
        if (same_key(k, key)) {
            return v;
        }
    }
    return {};
}

/// Gives the path of a media file as the project file stores it: relative when the file is in the folder of
/// the project or below it.
std::string stored_path(const std::filesystem::path& media, const std::filesystem::path& folder) {
    std::error_code ec;
    const auto rel = std::filesystem::relative(media, folder, ec);
    if (!ec && !rel.empty() && rel.native().find(std::filesystem::path("..").native()) != 0) {
        return path_to_utf8(rel.generic_string());
    }
    return path_to_utf8(media);
}

/// Gives the absolute path of a stored media path.
std::filesystem::path resolve(const std::string& stored, const std::filesystem::path& folder) {
    const auto p = path_from_utf8(stored);
    return p.is_absolute() ? p : folder / p;
}

/// Calls a progress function for part i of n.
void report(const std::function<void(f64)>& progress, usize i, usize n) {
    if (progress) {
        progress(n == 0 ? 1.0 : static_cast<f64>(i) / static_cast<f64>(n));
    }
}

}  // namespace

/// Decodes a DSD file with the converter of core, and other files with FFmpeg.
Result<CdAudio> decode_cd_audio(const std::filesystem::path& file, const std::atomic<bool>* cancel) {
    if (is_dsd_file(file)) {
        auto dsd = read_dsd_as_pcm(file, mastering::cd_sample_rate, cancel);
        if (!dsd.ok()) {
            return dsd.error();
        }
        return CdAudio{std::move(dsd.value().audio), std::move(dsd.value().tags)};
    }
    media::DecoderOptions options;
    options.sample_rate = mastering::cd_sample_rate;
    options.channels = 2;
    auto decoder = media::Decoder::open(file, options);
    if (!decoder.ok()) {
        return decoder.error();
    }
    auto& d = *decoder.value();
    CdAudio out;
    out.tags = d.info().tags;
    out.audio.sample_rate = d.sample_rate();
    out.audio.channels = d.channels();
    std::vector<f32> buffer(kReadFrames * out.audio.channels);
    for (;;) {
        if (cancel != nullptr && *cancel) {
            return fail(ErrorCode::conflict, "The decode was cancelled.");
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

/// Registers the media file with its length and keeps its audio.
Result<u64> CdProject::add_audio(const std::filesystem::path& file, CdAudio decoded) {
    if (decoded.audio.frames() == 0) {
        return fail(ErrorCode::invalid_argument, "\"" + path_to_utf8(file.filename()) + "\" has no audio.");
    }
    mastering::Media m;
    m.path = path_to_utf8(std::filesystem::absolute(file));
    const auto title = tag_value(decoded.tags, "title");
    m.name = title.empty() ? path_to_utf8(file.stem()) : title;
    m.samples = static_cast<s64>(decoded.audio.frames());
    m.channels = decoded.audio.channels;
    auto id = timeline_.add_media(m);
    if (!id.ok()) {
        return id.error();
    }
    audio_[id.value()] = std::make_shared<const formats::PcmAudio>(std::move(decoded.audio));
    return id.value();
}

/// Decodes a file and adds it.
Result<u64> CdProject::add_file(const std::filesystem::path& file, const std::atomic<bool>* cancel) {
    auto decoded = decode_cd_audio(file, cancel);
    if (!decoded.ok()) {
        return decoded.error();
    }
    return add_audio(file, std::move(decoded).value());
}

/// Decodes each file, then appends it with the text of its tags, all in one undo group.
Result<void> CdProject::append_files(const std::vector<std::filesystem::path>& files,
                                     const std::function<void(f64)>& progress, const std::atomic<bool>* cancel) {
    std::vector<CdAudio> decoded;
    for (usize i = 0; i < files.size(); ++i) {
        report(progress, i, files.size());
        auto d = decode_cd_audio(files[i], cancel);
        if (!d.ok()) {
            return fail(d.error().code, "\"" + path_to_utf8(files[i].filename()) + "\": " + d.error().message);
        }
        decoded.push_back(std::move(d).value());
    }
    timeline_.begin_group("Add Audio Files");
    Result<void> out;
    for (usize i = 0; i < files.size() && out.ok(); ++i) {
        const auto artist = tag_value(decoded[i].tags, "artist");
        auto media = add_audio(files[i], std::move(decoded[i]));
        if (!media.ok()) {
            out = media.error();
            break;
        }
        const bool auto_tracks = timeline_.disc().auto_tracks;
        auto event = timeline_.append_media(media.value());
        if (!event.ok()) {
            out = event.error();
            break;
        }
        if (auto_tracks && !artist.empty() && !timeline_.tracks().empty()) {
            const auto& track = timeline_.tracks().back();
            auto data = track.data;
            data.performer = artist;
            if (auto r = timeline_.set_track_data(track.id, data); !r.ok()) {
                out = r.error();
            }
        }
    }
    timeline_.end_group();
    report(progress, 1, 1);
    return out;
}

/// Decodes the files of the sheet and replaces the timeline.
Result<void> CdProject::import_cue(const std::filesystem::path& cue, const std::function<void(f64)>& progress,
                                   const std::atomic<bool>* cancel) {
    auto sheet = formats::read_cue(cue);
    if (!sheet.ok()) {
        return sheet.error();
    }
    const auto folder = cue.parent_path();
    std::vector<mastering::Media> media;
    std::vector<CdAudio> decoded;
    for (usize i = 0; i < sheet.value().files.size(); ++i) {
        report(progress, i, sheet.value().files.size());
        const auto path = resolve(sheet.value().files[i].path, folder);
        auto d = decode_cd_audio(path, cancel);
        if (!d.ok()) {
            return fail(d.error().code, "\"" + sheet.value().files[i].path + "\": " + d.error().message);
        }
        mastering::Media m;
        m.path = path_to_utf8(std::filesystem::absolute(path));
        m.name = path_to_utf8(path.stem());
        m.samples = static_cast<s64>(d.value().audio.frames());
        m.channels = d.value().audio.channels;
        media.push_back(std::move(m));
        decoded.push_back(std::move(d).value());
    }
    auto state = mastering::timeline_from_cue(sheet.value(), media);
    if (!state.ok()) {
        return state.error();
    }
    // Keep the disc settings of the project that are not in a CUE sheet.
    state.value().disc.cd_minutes = timeline_.disc().cd_minutes;
    state.value().disc.default_pause = timeline_.disc().default_pause;
    state.value().disc.auto_tracks = timeline_.disc().auto_tracks;
    mastering::MediaAudio audio;
    for (usize i = 0; i < decoded.size(); ++i) {
        audio[state.value().media[i].id] = std::make_shared<const formats::PcmAudio>(std::move(decoded[i].audio));
    }
    if (auto r = timeline_.replace(std::move(state).value(), "Import CUE Sheet"); !r.ok()) {
        return r;
    }
    audio_ = std::move(audio);
    report(progress, 1, 1);
    return {};
}

/// Reads the project file, resolves the media paths and decodes the media.
Result<CdProject> CdProject::open(const std::filesystem::path& file, const std::function<void(f64)>& progress,
                                  const std::atomic<bool>* cancel) {
    auto state = mastering::read_timeline_project(file);
    if (!state.ok()) {
        return state.error();
    }
    const auto folder = std::filesystem::absolute(file).parent_path();
    auto& s = state.value();
    CdProject project;
    for (usize i = 0; i < s.media.size(); ++i) {
        report(progress, i, s.media.size());
        auto& m = s.media[i];
        const auto path = resolve(m.path, folder);
        std::error_code ec;
        if (!std::filesystem::exists(path, ec)) {
            return fail(ErrorCode::not_found, "The media file \"" + path_to_utf8(path) + "\" is missing.");
        }
        auto d = decode_cd_audio(path, cancel);
        if (!d.ok()) {
            return fail(d.error().code, "\"" + path_to_utf8(path.filename()) + "\": " + d.error().message);
        }
        if (static_cast<s64>(d.value().audio.frames()) != m.samples) {
            m.samples = static_cast<s64>(d.value().audio.frames());  // the file changed: keep its real length
        }
        m.path = path_to_utf8(path);
        project.audio_[m.id] = std::make_shared<const formats::PcmAudio>(std::move(d.value().audio));
    }
    auto timeline = mastering::Timeline::from_state(std::move(s));
    if (!timeline.ok()) {
        return timeline.error();
    }
    project.timeline_ = std::move(timeline).value();
    project.file_ = file;
    project.saved_revision_ = project.timeline_.revision();
    report(progress, 1, 1);
    return project;
}

/// Writes the state with media paths relative to the folder of the file.
Result<void> CdProject::save(const std::filesystem::path& file) {
    auto state = timeline_.state();
    const auto folder = std::filesystem::absolute(file).parent_path();
    for (auto& m : state.media) {
        m.path = stored_path(path_from_utf8(m.path), folder);
    }
    if (auto r = mastering::write_timeline_project(file, state); !r.ok()) {
        return r;
    }
    file_ = file;
    saved_revision_ = timeline_.revision();
    return {};
}

/// Makes the plan when the timeline changed since the last plan.
Result<std::shared_ptr<const mastering::RenderPlan>> CdProject::plan() {
    if (!plan_ || plan_revision_ != timeline_.revision()) {
        auto p = mastering::RenderPlan::make(timeline_.state(), audio_);
        if (!p.ok()) {
            return p.error();
        }
        plan_ = std::move(p).value();
        plan_revision_ = timeline_.revision();
    }
    return plan_;
}

/// Lists the tracks with their lengths up to the pause of the next track.
std::vector<CdTrackRow> CdProject::track_rows() const {
    std::vector<CdTrackRow> rows;
    const auto& tracks = timeline_.tracks();
    const s64 end = timeline_.end();
    for (usize i = 0; i < tracks.size(); ++i) {
        const auto& t = tracks[i];
        CdTrackRow r;
        r.number = static_cast<int>(i + 1);
        r.marker = t.id;
        r.start = t.position;
        const s64 stop = i + 1 < tracks.size() ? tracks[i + 1].position - tracks[i + 1].pause : end;
        r.length = std::max<s64>(0, stop - t.position);
        r.pause = i == 0 ? 0 : t.pause;
        for (const auto& x : timeline_.indexes()) {
            if (x.position > t.position && x.position < stop) {
                ++r.indexes;
            }
        }
        r.title = t.data.title;
        r.performer = t.data.performer;
        r.isrc = t.data.isrc;
        rows.push_back(std::move(r));
    }
    return rows;
}

/// Formats the remaining sectors as hh:mm:ss.
std::string CdProject::time_remaining_text() const {
    const s64 left = timeline_.remaining_sectors();
    const s64 s = (left < 0 ? -left : left) / mastering::sectors_per_second;
    char buf[64];
    std::snprintf(buf, sizeof buf, "Project Time Remaining: %s%02lld:%02lld:%02lld", left < 0 ? "-" : "",
                  static_cast<long long>(s / 3600), static_cast<long long>(s / 60 % 60),
                  static_cast<long long>(s % 60));
    return buf;
}

/// Exports the timeline as a DDP fileset.
Result<mastering::DiscExportReport> CdProject::export_ddp(const std::filesystem::path& directory,
                                                          const mastering::DiscExportOptions& options,
                                                          const std::function<bool(f64)>& progress) {
    return mastering::export_timeline_ddp(directory, timeline_.state(), audio_, options, progress);
}

/// Exports the timeline as WAV and CUE.
Result<mastering::DiscExportReport> CdProject::export_wav_cue(const std::filesystem::path& directory,
                                                              std::string_view name,
                                                              const mastering::DiscExportOptions& options,
                                                              const std::function<bool(f64)>& progress) {
    return mastering::export_timeline_wav_cue(directory, name, timeline_.state(), audio_, options, progress);
}

/// Makes the disc and its audio stream.
Result<std::pair<mastering::TimelineDisc, mastering::DiscOutput>> CdProject::burn_source(
    const mastering::DiscOutputOptions& options) {
    auto disc = mastering::make_disc(timeline_.state());
    if (!disc.ok()) {
        return disc.error();
    }
    auto p = plan();
    if (!p.ok()) {
        return p.error();
    }
    auto out = mastering::make_disc_output(p.value(), disc.value(), options);
    if (!out.ok()) {
        return out.error();
    }
    return std::make_pair(std::move(disc).value(), std::move(out).value());
}

/// Writes one line for each track, with times in the format.
std::string format_track_list(const CdProject& project, mastering::TimeFormat format) {
    std::string out;
    /// Formats a sector count in the format.
    const auto t = [&](s64 sectors) { return mastering::format_time(mastering::sector_to_samples(sectors), format); };
    for (const auto& r : project.track_rows()) {
        char num[8];
        std::snprintf(num, sizeof num, "%02d", r.number);
        out += std::string(num) + "  " + t(r.start) + "  " + t(r.length) + "  pause " + t(r.pause);
        if (r.indexes > 0) {
            out += "  +" + std::to_string(r.indexes) + " index";
        }
        if (!r.isrc.empty()) {
            out += "  " + r.isrc;
        }
        out += "  " + r.title;
        if (!r.performer.empty()) {
            out += " / " + r.performer;
        }
        out += "\n";
    }
    return out;
}

}  // namespace dc::dub
