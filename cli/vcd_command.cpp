// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include "vcd_command.hpp"

#include "video_project_edit.hpp"

#include <deckcast/base/path.hpp>
#include <deckcast/dub/dvd_project.hpp>
#include <deckcast/dub/vcd_author.hpp>
#include <deckcast/dub/vcd_project.hpp>

#include <cstdio>
#include <string>
#include <system_error>
#include <utility>

namespace dc::dub::cli {
namespace {

/// Prints an error message. Gives the exit code of a failure.
int failed(const std::string& text) {
    std::fprintf(stderr, "deckcast-dub-cli: %s\n", text.c_str());
    return 1;
}

/// Gives the name of a disc format.
const char* kind_name(vcd::DiscKind kind) noexcept {
    return kind == vcd::DiscKind::super_video_cd ? "Super Video CD" : "Video CD";
}

/// Makes a new project from the options.
VcdProject make_project(const Options& o, const std::string& name) {
    return new_vcd_project(name, o.vcd_super ? vcd::DiscKind::super_video_cd : vcd::DiscKind::video_cd,
                           o.dvd_standard == "pal" ? dvd::VideoStandard::pal : dvd::VideoStandard::ntsc);
}

/// Puts the settings of the options into a project.
void set_settings(const Options& o, VcdSettings& settings) {
    settings.album = o.vcd_album.value_or(settings.album);
    settings.cdi_player = o.vcd_cdi_player.value_or(settings.cdi_player);
    if (o.vcd_files) {
        settings.files = *o.vcd_files == "none" ? std::string() : *o.vcd_files;
    }
    if (o.dvd_video_kbps != 0) {
        settings.video_kbps = o.dvd_video_kbps;
    }
}

/// Prints the project, its settings and its parts.
void print_project(const VcdProject& project) {
    const auto& p = project.content;
    const auto& s = project.settings;
    std::printf("%s: %s, %s\n", p.name.c_str(), kind_name(s.kind),
                p.standard == dvd::VideoStandard::ntsc ? "NTSC" : "PAL");
    if (!s.album.empty()) {
        std::printf("album ID %s\n", s.album.c_str());
    }
    if (s.kind == vcd::DiscKind::super_video_cd) {
        std::printf("video %u kbit/s\n", s.video_kbps);
    } else {
        std::printf("CD-i player %s\n", s.cdi_player ? "on" : "off");
    }
    if (!s.files.empty()) {
        std::printf("files %s\n", s.files.c_str());
    }
    print_parts(p);
}

/// Draws the menus and makes the image. Prints the progress on the error stream, then the result.
int make_image(const Options& o, const VcdProject& project, const std::filesystem::path& base,
               const std::filesystem::path& bin, const std::atomic<bool>* cancel) {
    NumberPagePainter painter(base);
    auto pages = paint_dvd_pages(numbered_vcd_menus(project.content), painter);
    if (!pages.ok()) {
        return failed(pages.error().message);
    }
    VcdImageOptions options;
    options.bin = bin;
    options.overwrite = o.settings.overwrite;
    options.keep_streams = o.dvd_keep_streams;
    /// Prints the stage and the part done on one line of the error stream.
    auto progress = [](const VcdImageProgress& p) {
        static constexpr const char* kStages[] = {"Titles", "Menus", "Reading", "Writing"};
        const f64 part = p.total > 0 ? static_cast<f64>(p.done) / static_cast<f64>(p.total) : 0.0;
        std::fprintf(stderr, "\r%-8s %3.0f%%", kStages[static_cast<usize>(p.stage)], part * 100.0);
    };
    auto report = make_vcd_image(project, base, pages.value(), options, progress, cancel);
    std::fprintf(stderr, "\n");
    if (!report.ok()) {
        return failed(report.error().message);
    }
    const auto& r = report.value();
    for (const auto& warning : r.warnings) {
        std::fprintf(stderr, "warning: %s\n", warning.c_str());
    }
    std::printf("%s: %zu title(s) encoded, %zu used as they are, %zu menu page(s)%s\n",
                kind_name(project.settings.kind), r.encoded, r.copied, r.menu_pages,
                r.cdi_player ? ", CD-i player" : "");
    std::printf("%s\n%s\n%u sectors, %u:%02u minutes\n", path_to_utf8(r.bin).c_str(), path_to_utf8(r.cue).c_str(),
                r.sectors, r.sectors / 75 / 60, r.sectors / 75 % 60);
    if (o.dvd_keep_streams) {
        std::printf("Streams kept in %s\n", path_to_utf8(r.streams).c_str());
    }
    return 0;
}

/// Makes an image from video files, without a project file.
int make_quick(const Options& o, const std::atomic<bool>* cancel) {
    const auto& bin = o.dvd_project;
    auto project = make_project(o, o.dvd_name.empty() ? path_to_utf8(bin.stem()) : o.dvd_name);
    set_settings(o, project.settings);
    auto& p = project.content;
    for (const auto& file : o.dvd_args) {
        const std::string name = path_to_utf8(path_from_utf8(file).stem());
        const u64 title = dvd::add_video_title(p, name, file);
        add_menu_button(p, p.menus.front().id, name, {dvd::LinkKind::title, title});
    }
    if (!o.vcd_menu) {
        p.menus.clear();
    }
    return make_image(o, project, {}, bin, cancel);
}

}  // namespace

/// Reads the project, runs the action, and writes the project when it changed.
int run_vcd(const Options& o, const std::atomic<bool>* cancel) {
    const auto& act = o.dvd_action;
    const auto& file = o.dvd_project;
    if (act == "make") {
        return make_quick(o, cancel);
    }
    VcdProject project;
    if (act == "new") {
        std::error_code ec;
        if (std::filesystem::exists(file, ec)) {
            return failed(path_to_utf8(file) + " exists");
        }
        project = make_project(o, o.dvd_name.empty() ? path_to_utf8(file.stem()) : o.dvd_name);
        set_settings(o, project.settings);
    } else {
        auto read = read_vcd_project(file);
        if (!read.ok()) {
            return failed(read.error().message);
        }
        project = std::move(read).value();
    }
    if (act == "info") {
        print_project(project);
        return 0;
    }
    if (act == "check") {
        return print_issues(check_vcd_project(project));
    }
    if (act == "image") {
        return make_image(o, project, file.parent_path(), path_from_utf8(o.dvd_args[0]), cancel);
    }
    if (act == "set") {
        set_settings(o, project.settings);
    } else if (act != "new") {
        const int code = edit_video_project(o, project.content);
        if (code != kProjectChanged) {
            return code;
        }
    }
    auto written = write_vcd_project(file, project);
    return written.ok() ? 0 : failed(written.error().message);
}

}  // namespace dc::dub::cli
