// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/dub/dvd_encode.hpp>

#include <algorithm>
#include <cstdio>
#include <system_error>

namespace dc::dub {
namespace {

/// Gives the expected length of a clip in ticks: the picture time, the video part, or the rest of the video after
/// its start. A video that does not give its length counts as 0.
Result<s64> clip_length(const media::DvdClip& clip, s64 slide_time) {
    if (clip.kind == media::DvdClip::Kind::picture) {
        return clip.duration > 0 ? clip.duration : slide_time;
    }
    if (clip.out > clip.in) {
        return clip.out - clip.in;
    }
    auto info = media::probe_video(clip.path);
    if (!info.ok()) {
        return info.error();
    }
    return std::max<s64>(0, info.value().duration - clip.in);
}

}  // namespace

/// Keeps an absolute or empty path, else puts the path in the base folder.
std::filesystem::path dvd_full_path(const std::string& path, const std::filesystem::path& base) {
    std::filesystem::path p(path);
    if (p.empty() || p.is_absolute() || base.empty()) {
        return p;
    }
    return base / p;
}

/// Writes "TITLE_" and the number from 1 with two digits.
std::string dvd_title_file_name(usize index) {
    char text[32];
    std::snprintf(text, sizeof text, "TITLE_%02zu.mpg", index + 1);
    return text;
}

/// Maps the standard and the aspect of the project to the TV system and the shape of the encode.
media::DvdVideoFormat dvd_video_format(const dvd::Project& project, const DvdEncodeOptions& options) {
    media::DvdVideoFormat format;
    format.system = project.standard == dvd::VideoStandard::pal ? media::TvSystem::pal : media::TvSystem::ntsc;
    format.widescreen = project.aspect == dvd::Aspect::widescreen;
    format.video_kbps = options.video_kbps;
    format.audio_kbps = options.audio_kbps;
    return format;
}

/// Copies the parts, the music and the times of a title, with full paths.
media::DvdTitleSource dvd_title_source(const dvd::Title& title, const std::filesystem::path& base) {
    media::DvdTitleSource source;
    source.music = dvd_full_path(title.music, base);
    source.slide_time = title.slide_time;
    source.crossfade = title.crossfade;
    for (const auto& clip : title.clips) {
        media::DvdClip c;
        c.kind = clip.kind == dvd::ClipKind::picture ? media::DvdClip::Kind::picture : media::DvdClip::Kind::video;
        c.path = dvd_full_path(clip.path, base);
        c.in = clip.in;
        c.out = clip.out;
        c.duration = clip.duration;
        source.clips.push_back(std::move(c));
    }
    return source;
}

/// Adds the lengths of the clips.
Result<s64> dvd_title_length(const media::DvdTitleSource& source) {
    s64 total = 0;
    for (const auto& clip : source.clips) {
        auto length = clip_length(clip, source.slide_time);
        if (!length.ok()) {
            return length.error();
        }
        total += length.value();
    }
    return total;
}

/// Divides the free bits of the disc by the seconds, takes away the audio, and keeps the rate in its range.
u32 fit_video_kbps(s64 duration, dvd::DiscSize disc, u32 audio_kbps) noexcept {
    if (duration <= 0) {
        return kDvdMaxVideoKbps;
    }
    const double bits = static_cast<double>(dvd::disc_sectors(disc)) * 2048.0 * 8.0 * (1.0 - kDvdSpaceReserve);
    const double seconds = static_cast<double>(duration) / static_cast<double>(dvd::kTicksPerSecond);
    // The program stream adds about 2 % for the pack and packet headers.
    const double kbps = bits / seconds / 1000.0 / 1.02 - static_cast<double>(audio_kbps);
    return static_cast<u32>(
        std::clamp(kbps, static_cast<double>(kDvdMinVideoKbps), static_cast<double>(kDvdMaxVideoKbps)));
}

/// Maps each title, adds the lengths, then sets the rate.
Result<DvdEncodePlan> plan_dvd_encode(const dvd::Project& project, const std::filesystem::path& base,
                                      const std::filesystem::path& folder, const DvdEncodeOptions& options) {
    if (project.titles.empty()) {
        return fail(ErrorCode::invalid_argument, "The project has no titles to encode");
    }
    if (options.video_kbps != 0 && (options.video_kbps < 1000 || options.video_kbps > 9000)) {
        return fail(ErrorCode::invalid_argument, "The video rate must be 1000 to 9000 kbit/s");
    }
    DvdEncodePlan plan;
    plan.format = dvd_video_format(project, options);
    for (usize i = 0; i < project.titles.size(); ++i) {
        const auto& title = project.titles[i];
        if (title.clips.empty()) {
            return fail(ErrorCode::invalid_argument, "The title \"" + title.name + "\" has no video or pictures");
        }
        DvdTitlePlan t;
        t.title = title.id;
        t.name = title.name;
        t.file = folder / dvd_title_file_name(i);
        t.source = dvd_title_source(title, base);
        auto length = dvd_title_length(t.source);
        if (!length.ok()) {
            return length.error();
        }
        t.duration = length.value();
        plan.duration += t.duration;
        plan.titles.push_back(std::move(t));
    }
    if (options.video_kbps == 0) {
        plan.format.video_kbps = fit_video_kbps(plan.duration, project.disc, options.audio_kbps);
    }
    return plan;
}

/// Makes the folder, then encodes the titles one by one and adds their progress.
Result<std::vector<DvdTitleOutput>> encode_dvd_plan(const DvdEncodePlan& plan, const DvdProjectProgressFn& progress,
                                                    const std::atomic<bool>* cancel) {
    std::vector<DvdTitleOutput> outputs;
    if (!plan.titles.empty()) {
        std::error_code ec;
        std::filesystem::create_directories(plan.titles.front().file.parent_path(), ec);
        if (ec) {
            return fail(ErrorCode::io, "The folder " + plan.titles.front().file.parent_path().string() +
                                           " could not be made: " + ec.message());
        }
    }
    s64 before = 0;
    for (usize i = 0; i < plan.titles.size(); ++i) {
        const auto& title = plan.titles[i];
        /// Sends the progress of this title added to the titles before it.
        auto title_progress = [&](s64 done, s64 /*total*/) {
            if (progress) {
                progress({i, plan.titles.size(), before + done, std::max(plan.duration, before + done)});
            }
        };
        auto report = media::encode_dvd_title(title.source, title.file, plan.format, title_progress, cancel);
        if (!report.ok()) {
            return report.error();
        }
        before += report.value().duration;
        outputs.push_back({title.title, title.file, std::move(report).value()});
    }
    if (progress) {
        progress({plan.titles.size(), plan.titles.size(), before, before});
    }
    return outputs;
}

}  // namespace dc::dub
