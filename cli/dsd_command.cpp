// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include "dsd_command.hpp"

#include <deckcast/base/path.hpp>
#include <deckcast/dub/dsd_project.hpp>
#include <deckcast/dub/sacd_outputs.hpp>
#include <deckcast/sacd/project_file.hpp>

#include <algorithm>
#include <array>
#include <charconv>
#include <cstdio>
#include <filesystem>
#include <map>
#include <optional>
#include <string_view>

namespace dc::dub::cli {
namespace {

/// The actions of the dsd command.
constexpr std::array<std::string_view, 11> kActions{"new",   "info",   "check", "add",      "track",    "clip",
                                                    "album", "master", "image", "cd-layer", "audio-dvd"};
/// The options that take no value.
constexpr std::array<std::string_view, 5> kFlags{"--no-stereo", "--dst-stereo", "--no-dst", "--overwrite", "--dst"};
/// The names of the fade curves of --curve, in the order of dsp::FadeCurve.
constexpr std::array<std::string_view, 4> kCurves{"linear", "equal-power", "logarithmic", "s-curve"};

/// Prints a message on the error stream.
void say(const std::string& text) {
    std::fprintf(stderr, "deckcast-dub-cli: %s\n", text.c_str());
}

/// Reads a whole number from text, or gives no value.
std::optional<u64> to_number(std::string_view text) {
    u64 n = 0;
    const auto [end, ec] = std::from_chars(text.data(), text.data() + text.size(), n);
    if (ec != std::errc{} || end != text.data() + text.size()) {
        return std::nullopt;
    }
    return n;
}

/// Reads a decibel value from text, or gives no value.
std::optional<float> to_decibels(const std::string& text) {
    try {
        usize used = 0;
        const float v = std::stof(text, &used);
        if (used != text.size() || v < -60.0F || v > 20.0F) {
            return std::nullopt;
        }
        return v;
    } catch (...) {
        return std::nullopt;
    }
}

/// The parsed arguments and the work of one dsd command.
class DsdCommand {
public:
    /// Keeps the arguments.
    explicit DsdCommand(const std::vector<std::string>& args) : args_(args) {}

    /// Parses the arguments and runs the action. It gives the exit code.
    int run() {
        if (!parse()) {
            return 1;
        }
        if (action_ == "new") {
            return make_new();
        }
        auto read = sacd::read_project(project_file_);
        if (!read.ok()) {
            say(read.error().message);
            return 1;
        }
        project_ = std::move(read.value());
        if (action_ == "info") {
            print_info();
            return 0;
        }
        if (action_ == "check") {
            return check();
        }
        if (action_ == "master") {
            return master();
        }
        if (action_ == "image") {
            return image();
        }
        if (action_ == "cd-layer") {
            return cd_layer();
        }
        if (action_ == "audio-dvd") {
            return audio_dvd();
        }
        const int code = action_ == "add" ? add() : action_ == "track" ? track() : action_ == "clip" ? clip() : album();
        if (code != 0) {
            return code;
        }
        return save();
    }

private:
    /// Splits the arguments into the action, the project, the positional arguments and the options. It prints the
    /// problem and gives false for bad arguments.
    bool parse() {
        if (args_.empty() || std::find(kActions.begin(), kActions.end(), args_[0]) == kActions.end()) {
            say("dsd takes new, info, check, add, track, clip, album, master, image, cd-layer or audio-dvd");
            return false;
        }
        action_ = args_[0];
        if (args_.size() < 2 || args_[1].starts_with("-")) {
            say("dsd " + action_ + " needs the project file");
            return false;
        }
        project_file_ = dc::path_from_utf8(args_[1]);
        for (usize i = 2; i < args_.size(); ++i) {
            const std::string& a = args_[i];
            if (!a.starts_with("--")) {
                positional_.push_back(a);
                continue;
            }
            const bool area_flag = a == "--multichannel" && action_ != "new";
            if (area_flag || std::find(kFlags.begin(), kFlags.end(), a) != kFlags.end()) {
                options_.insert({a, ""});
                continue;
            }
            if (i + 1 >= args_.size()) {
                say(a + " needs a value");
                return false;
            }
            options_.insert({a, args_[++i]});
        }
        const usize n = positional_.size();
        const bool good = action_ == "add"                          ? n >= 1
                          : action_ == "track" || action_ == "clip" ? n == 1
                          : action_ == "master" || action_ == "image" || action_ == "cd-layer" || action_ == "audio-dvd"
                              ? n == 1
                              : n == 0;
        if (!good) {
            say("Wrong count of arguments for dsd " + action_);
            return false;
        }
        return true;
    }

    /// Gives the value of an option, or no value when it is not given.
    std::optional<std::string> option(const std::string& name) const {
        const auto it = options_.find(name);
        return it == options_.end() ? std::nullopt : std::optional<std::string>(it->second);
    }

    /// Gives all values of an option that can come more than once.
    std::vector<std::string> options(const std::string& name) const {
        std::vector<std::string> out;
        const auto [first, last] = options_.equal_range(name);
        for (auto it = first; it != last; ++it) {
            out.push_back(it->second);
        }
        return out;
    }

    /// Tells if an option is given.
    bool has(const std::string& name) const { return options_.contains(name); }

    /// Reads a time code option into value. It prints the problem and gives false for bad text.
    bool time_option(const std::string& name, u64& value) const {
        const auto text = option(name);
        if (!text) {
            return true;
        }
        const auto t = sacd::parse_timecode(*text);
        if (!t) {
            say(name + " takes a time MMM:SS:FF (75 frames each second), not " + *text);
            return false;
        }
        value = *t;
        return true;
    }

    /// Gives the disc of --disc (default 1). It prints the problem and gives nullptr when it does not exist.
    sacd::Disc* find_disc() {
        u16 number = 1;
        if (const auto d = option("--disc")) {
            const auto n = to_number(*d);
            if (!n || *n == 0 || *n > 65535) {
                say("--disc takes a disc number, not " + *d);
                return nullptr;
            }
            number = static_cast<u16>(*n);
        }
        auto* disc = dc::dub::find_dsd_disc(project_, number);
        if (disc == nullptr) {
            say("The project has no disc " + std::to_string(number));
        }
        return disc;
    }

    /// Gives the disc of --disc (default 1) and the area of --multichannel. It prints the problem and gives nullptr
    /// when they do not exist.
    std::pair<sacd::Disc*, sacd::Area*> target() {
        auto* disc = find_disc();
        if (disc == nullptr) {
            return {nullptr, nullptr};
        }
        const u16 number = disc->number;
        auto* area = dc::dub::dsd_area(*disc, has("--multichannel"));
        if (area == nullptr) {
            say(std::string("Disc ") + std::to_string(number) + " has no " +
                (has("--multichannel") ? "multi-channel" : "stereo") + " area");
        }
        return {disc, area};
    }

    /// Gives the 1-based item of a list from the positional argument, or prints the problem and gives no value.
    std::optional<usize> item_number(usize count, const char* what) const {
        const auto n = to_number(positional_[0]);
        if (!n || *n == 0 || *n > count) {
            say(std::string("There is no ") + what + " " + positional_[0]);
            return std::nullopt;
        }
        return static_cast<usize>(*n - 1);
    }

    /// Writes the project file.
    int save() {
        if (auto r = sacd::write_project(project_file_, project_); !r.ok()) {
            say(r.error().message);
            return 1;
        }
        return 0;
    }

    /// Makes a new project file.
    int make_new() {
        if (std::filesystem::exists(project_file_)) {
            say(dc::path_to_utf8(project_file_) + " exists");
            return 1;
        }
        project_ = sacd::new_project(option("--title").value_or(dc::path_to_utf8(project_file_.stem())));
        if (const auto a = option("--artist")) {
            sacd::set_text(project_.texts, 0, sacd::TextType::performer, *a);
        }
        if (const auto mc = option("--multichannel")) {
            if (*mc != "5" && *mc != "6") {
                say("--multichannel takes 5 or 6");
                return 1;
            }
            sacd::Area area;
            area.kind = *mc == "5" ? sacd::AreaKind::five : sacd::AreaKind::six;
            project_.discs[0].multichannel = area;
        }
        if (has("--no-stereo")) {
            if (!project_.discs[0].multichannel) {
                say("--no-stereo needs --multichannel");
                return 1;
            }
            project_.discs[0].stereo.reset();
        }
        return save();
    }

    /// Prints the album, the discs, the areas, the clips and the tracks.
    void print_info() const {
        std::printf("Album: %s", sacd::text_of(project_.texts, 0, sacd::TextType::title).c_str());
        if (const auto a = sacd::text_of(project_.texts, 0, sacd::TextType::performer); !a.empty()) {
            std::printf(" (%s)", a.c_str());
        }
        std::printf("\n");
        for (const auto& disc : project_.discs) {
            std::printf("Disc %u: image name %s\n", static_cast<unsigned>(disc.number),
                        disc.image_name.empty() ? "(none)" : disc.image_name.c_str());
            for (const auto* area :
                 {disc.stereo ? &*disc.stereo : nullptr, disc.multichannel ? &*disc.multichannel : nullptr}) {
                if (area == nullptr) {
                    continue;
                }
                std::printf("  %u-channel area, %s\n", sacd::area_channels(area->kind),
                            sacd::format_timecode(sacd::area_length(*area)).c_str());
                for (usize i = 0; i < area->clips.size(); ++i) {
                    const auto& c = area->clips[i];
                    std::printf("    clip %zu: %s from %s, %s", i + 1, c.file.c_str(),
                                sacd::format_timecode(c.source_start).c_str(), sacd::format_timecode(c.length).c_str());
                    if (c.gain_db != 0.0F) {
                        std::printf(", %+.1f dB", static_cast<double>(c.gain_db));
                    }
                    if (c.fade_in != 0 || c.fade_out != 0) {
                        std::printf(", fades %s and %s", sacd::format_timecode(c.fade_in).c_str(),
                                    sacd::format_timecode(c.fade_out).c_str());
                    }
                    std::printf("\n");
                }
                for (usize i = 0; i < area->tracks.size(); ++i) {
                    const auto& t = area->tracks[i];
                    std::printf("    track %zu: %s  %s  %s", i + 1, sacd::format_timecode(t.start).c_str(),
                                sacd::format_timecode(t.length).c_str(),
                                sacd::text_of(t.texts, 0, sacd::TextType::title).c_str());
                    if (!t.isrc.empty()) {
                        std::printf("  ISRC %s", t.isrc.c_str());
                    }
                    for (const u64 index : t.indexes) {
                        std::printf("  index %s", sacd::format_timecode(index).c_str());
                    }
                    std::printf("\n");
                }
            }
        }
    }

    /// Prints the issues of the rules check. It gives 2 when there is an error.
    int check() const {
        const auto issues = dc::dub::check_dsd_project(project_);
        for (const auto& issue : issues) {
            std::printf("%s: %s\n", issue.severity == sacd::Severity::error ? "error" : "warning",
                        issue.message.c_str());
        }
        if (issues.empty()) {
            std::printf("No problems\n");
        }
        return sacd::has_errors(issues) ? 2 : 0;
    }

    /// Adds files to an area.
    int add() {
        auto [disc, area] = target();
        if (area == nullptr) {
            return 1;
        }
        std::vector<std::filesystem::path> files;
        for (const auto& f : positional_) {
            files.push_back(dc::path_from_utf8(f));
        }
        if (auto r = dc::dub::add_dsd_files(project_, *area, files); !r.ok()) {
            say(r.error().message);
            return 1;
        }
        return 0;
    }

    /// Changes a track: its text, ISRC, times and index points.
    int track() {
        auto [disc, area] = target();
        if (area == nullptr) {
            return 1;
        }
        const auto n = item_number(area->tracks.size(), "track");
        if (!n) {
            return 1;
        }
        auto& t = area->tracks[*n];
        if (!time_option("--start", t.start) || !time_option("--length", t.length)) {
            return 1;
        }
        if (const auto v = option("--title")) {
            sacd::set_text(t.texts, 0, sacd::TextType::title, *v);
        }
        if (const auto v = option("--performer")) {
            sacd::set_text(t.texts, 0, sacd::TextType::performer, *v);
        }
        if (const auto v = option("--isrc")) {
            t.isrc = *v;
        }
        const auto indexes = options("--index");
        if (!indexes.empty()) {
            t.indexes.clear();
            for (const auto& text : indexes) {
                if (text == "none") {
                    continue;
                }
                const auto at = sacd::parse_timecode(text);
                if (!at) {
                    say("--index takes a time MMM:SS:FF in the area, or none, not " + text);
                    return 1;
                }
                t.indexes.push_back(*at);
            }
            std::sort(t.indexes.begin(), t.indexes.end());
        }
        return 0;
    }

    /// Changes a clip: its place in the file, its length, its gain and its fades. When the area has one track for
    /// each clip, the tracks follow the new clip times.
    int clip() {
        auto [disc, area] = target();
        if (area == nullptr) {
            return 1;
        }
        const auto n = item_number(area->clips.size(), "clip");
        if (!n) {
            return 1;
        }
        auto& c = area->clips[*n];
        if (!time_option("--start", c.source_start) || !time_option("--length", c.length) ||
            !time_option("--fade-in", c.fade_in) || !time_option("--fade-out", c.fade_out)) {
            return 1;
        }
        if (const auto v = option("--gain")) {
            const auto db = to_decibels(*v);
            if (!db) {
                say("--gain takes -60 to 20 dB, not " + *v);
                return 1;
            }
            c.gain_db = *db;
        }
        if (const auto v = option("--curve")) {
            const auto it = std::find(kCurves.begin(), kCurves.end(), *v);
            if (it == kCurves.end()) {
                say("--curve takes linear, equal-power, logarithmic or s-curve");
                return 1;
            }
            c.curve = static_cast<dc::dsp::FadeCurve>(it - kCurves.begin());
        }
        if (area->tracks.size() == area->clips.size()) {
            sacd::tracks_from_clips(project_, *area);
        }
        return 0;
    }

    /// Changes the album and the disc: the text, the catalog number, the image name, the genre and the date.
    int album() {
        auto [disc, area] = target();
        if (disc == nullptr) {
            return 1;
        }
        if (const auto v = option("--title")) {
            sacd::set_text(project_.texts, 0, sacd::TextType::title, *v);
        }
        if (const auto v = option("--artist")) {
            sacd::set_text(project_.texts, 0, sacd::TextType::performer, *v);
        }
        if (const auto v = option("--catalog")) {
            project_.catalog = *v;
        }
        if (const auto v = option("--image-name")) {
            disc->image_name = *v;
        }
        if (const auto v = option("--genre")) {
            const auto g = to_number(*v);
            if (!g || *g > 29) {
                say("--genre takes a general genre 1 to 29, or 0 for none");
                return 1;
            }
            project_.genre = *g == 0 ? sacd::Genre{} : sacd::Genre{sacd::GenreTable::general, static_cast<u16>(*g)};
        }
        if (const auto v = option("--date")) {
            const auto y = v->size() == 10 ? to_number(v->substr(0, 4)) : std::nullopt;
            const auto m = v->size() == 10 ? to_number(v->substr(5, 2)) : std::nullopt;
            const auto d = v->size() == 10 ? to_number(v->substr(8, 2)) : std::nullopt;
            if (!y || !m || !d || (*v)[4] != '-' || (*v)[7] != '-') {
                say("--date takes YYYY-MM-DD, not " + *v);
                return 1;
            }
            project_.date = {static_cast<u16>(*y), static_cast<dc::u8>(*m), static_cast<dc::u8>(*d)};
        }
        return 0;
    }

    /// Writes the DSDIFF Edited Master of an area.
    int master() {
        auto [disc, area] = target();
        if (area == nullptr) {
            return 1;
        }
        const auto file = dc::path_from_utf8(positional_[0]);
        if (std::filesystem::exists(file)) {
            say(positional_[0] + " exists");
            return 1;
        }
        auto report = dc::dub::write_dsd_master(project_, *disc, *area, file, dc::dub::DsdMasterOptions{has("--dst")},
                                                progress_printer("Rendering"));
        std::fprintf(stderr, "\n");
        if (!report.ok()) {
            say(report.error().message);
            return 1;
        }
        const auto& r = report.value();
        std::printf("%s: %s, %llu clip(s) (%llu with no gain or fades), %llu edit(s), %.1f MB\n",
                    positional_[0].c_str(), sacd::format_timecode(r.render.frames).c_str(),
                    static_cast<unsigned long long>(r.render.clips),
                    static_cast<unsigned long long>(r.render.kept_clips),
                    static_cast<unsigned long long>(r.render.edits), static_cast<double>(r.bytes) / 1e6);
        if (r.coded_frames + r.plain_frames > 0) {
            std::printf("DST: %llu frame(s) coded, %llu stored plain\n",
                        static_cast<unsigned long long>(r.coded_frames),
                        static_cast<unsigned long long>(r.plain_frames));
        }
        return 0;
    }

    /// Writes the SACD disc image of a disc.
    int image() {
        auto* disc = find_disc();
        if (disc == nullptr) {
            return 1;
        }
        const auto file = dc::path_from_utf8(positional_[0]);
        if (std::filesystem::exists(file) && !has("--overwrite")) {
            say(positional_[0] + " exists");
            return 1;
        }
        dc::dub::SacdImageSettings settings;
        settings.dst_stereo = has("--dst-stereo");
        settings.dst_multichannel = !has("--no-dst");
        auto report = dc::dub::write_sacd_disc_image(project_, *disc, file, settings, progress_printer("Rendering"));
        std::fprintf(stderr, "\n");
        if (!report.ok()) {
            say(report.error().message);
            return 1;
        }
        const auto& r = report.value();
        std::printf("%s: %llu sectors, %.1f MB", positional_[0].c_str(),
                    static_cast<unsigned long long>(r.image.sectors), static_cast<double>(r.bytes) / 1e6);
        for (const auto* a : {&r.image.stereo, &r.image.multichannel}) {
            if (a->present) {
                std::printf(", %s %s", a == &r.image.stereo ? "stereo" : "multi-channel", a->dst ? "DST" : "plain DSD");
            }
        }
        std::printf("\n");
        if (r.coded_frames + r.plain_frames > 0) {
            std::printf("DST: %llu frame(s) coded, %llu stored plain\n",
                        static_cast<unsigned long long>(r.coded_frames),
                        static_cast<unsigned long long>(r.plain_frames));
        }
        const u64 dropped = r.image.stereo.dropped_indexes + r.image.multichannel.dropped_indexes;
        if (dropped > 0) {
            std::printf("Note: %llu index point(s) are not in the image\n", static_cast<unsigned long long>(dropped));
        }
        return 0;
    }

    /// Writes the CD layer of a disc: WAV files, a CUE sheet and, with --ddp, a DDP fileset.
    int cd_layer() {
        auto* disc = find_disc();
        if (disc == nullptr) {
            return 1;
        }
        dc::dub::CdLayerSettings settings;
        settings.output_dir = dc::path_from_utf8(positional_[0]);
        if (const auto d = option("--ddp")) {
            settings.ddp_dir = dc::path_from_utf8(*d);
        }
        settings.overwrite = has("--overwrite");
        auto report = dc::dub::write_sacd_cd_layer(project_, *disc, settings, progress_printer("Converting"));
        std::fprintf(stderr, "\n");
        if (!report.ok()) {
            say(report.error().message);
            return 1;
        }
        const auto& r = report.value();
        std::printf("%s: %zu track(s), %s", dc::path_to_utf8(r.cue).c_str(), r.tracks.size(),
                    sacd::format_timecode(r.sectors).c_str());
        if (r.ddp) {
            std::printf(", DDP in %s", dc::path_to_utf8(*r.ddp).c_str());
        }
        std::printf("\n");
        if (r.clipped > 0) {
            std::printf("Note: %llu sample(s) were clipped to 16 bits\n", static_cast<unsigned long long>(r.clipped));
        }
        return 0;
    }

    /// Writes the SA-CD audio DVD of a disc: a DSF file for each track and, with --iso, an image of the album folder.
    int audio_dvd() {
        auto* disc = find_disc();
        if (disc == nullptr) {
            return 1;
        }
        dc::dub::AudioDvdSettings settings;
        settings.output_dir = dc::path_from_utf8(positional_[0]);
        if (const auto iso = option("--iso")) {
            settings.iso = dc::path_from_utf8(*iso);
        }
        settings.overwrite = has("--overwrite");
        auto report = dc::dub::write_sacd_audio_dvd(project_, *disc, settings, progress_printer("Writing"));
        std::fprintf(stderr, "\n");
        if (!report.ok()) {
            say(report.error().message);
            return 1;
        }
        const auto& r = report.value();
        std::printf("%s: %zu stereo and %zu multi-channel DSF file(s), %.1f MB\n",
                    dc::path_to_utf8(r.album_dir).c_str(), r.stereo.size(), r.multichannel.size(),
                    static_cast<double>(r.bytes) / 1e6);
        if (r.iso) {
            std::printf("%s: %.1f MB, for a %s DVD\n", dc::path_to_utf8(*r.iso).c_str(),
                        static_cast<double>(r.iso_bytes) / 1e6, r.dual_layer ? "dual-layer" : "single-layer");
        }
        return 0;
    }

    /// Gives a progress function that prints a label and the part done on one line of the error stream.
    static sacd::RenderProgressFn progress_printer(const char* label) {
        return [label](u64 done, u64 total) {
            /// Prints the part done.
            std::fprintf(stderr, "\r%s: %3.0f%%", label,
                         total > 0 ? 100.0 * static_cast<double>(done) / static_cast<double>(total) : 100.0);
        };
    }

    const std::vector<std::string>& args_;             ///< The arguments after "dsd".
    std::string action_;                               ///< The action.
    std::filesystem::path project_file_;               ///< The project file.
    std::vector<std::string> positional_;              ///< The arguments of the action that are not options.
    std::multimap<std::string, std::string> options_;  ///< The options and their values.
    sacd::Project project_;                            ///< The project.
};

}  // namespace

/// Runs a DsdCommand.
int run_dsd(const std::vector<std::string>& args) {
    return DsdCommand(args).run();
}

}  // namespace dc::dub::cli
