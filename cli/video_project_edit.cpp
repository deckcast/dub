// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include "video_project_edit.hpp"

#include <deckcast/dub/dvd_author.hpp>
#include <deckcast/dub/dvd_project.hpp>
#include <deckcast/dvd/navigation.hpp>
#include <deckcast/dvd/script_text.hpp>

#include <cstdio>
#include <fstream>
#include <iostream>
#include <iterator>
#include <string>

namespace dc::dub::cli {
namespace {

/// Prints a message on the error stream.
void say(const std::string& text) {
    std::fprintf(stderr, "deckcast-dub-cli: %s\n", text.c_str());
}

/// Finds a title of a DVD project by its id or its name, or gives 0.
u64 find_dvd_title(const dvd::Project& project, const std::string& key) {
    for (const auto& t : project.titles) {
        if (std::to_string(t.id) == key || t.name == key) {
            return t.id;
        }
    }
    return 0;
}

/// Finds a menu of a DVD project by its id or its name, or gives 0.
u64 find_dvd_menu(const dvd::Project& project, const std::string& key) {
    for (const auto& m : project.menus) {
        if (std::to_string(m.id) == key || m.name == key) {
            return m.id;
        }
    }
    return 0;
}

/// Runs dvd menu: sets the background, the music and the length of a menu from the options, then prints them. Gives
/// kProjectChanged when the project must be saved, else the exit code.
int run_dvd_menu_action(const Options& o, dvd::Project& project) {
    const u64 id = find_dvd_menu(project, o.dvd_args[0]);
    auto* menu = project.find_menu(id);
    if (menu == nullptr) {
        say("no menu " + o.dvd_args[0]);
        return 1;
    }
    const bool change = o.dvd_background || o.dvd_music || o.dvd_length;
    if (o.dvd_length) {
        if (auto ok = set_dvd_menu_length(*menu, *o.dvd_length); !ok.ok()) {
            say("" + ok.error().message);
            return 1;
        }
    }
    if (o.dvd_background) {
        menu->background = *o.dvd_background == "none" ? std::string() : *o.dvd_background;
    }
    if (o.dvd_music) {
        menu->music = *o.dvd_music == "none" ? std::string() : *o.dvd_music;
    }
    const bool moving = dvd_is_video_file(menu->background);
    std::printf("menu %llu  %s\n  background %s%s\n  music %s\n  length %s\n", static_cast<unsigned long long>(id),
                menu->name.c_str(), menu->background.empty() ? "none" : menu->background.c_str(),
                moving ? " (video, loops)" : "", menu->music.empty() ? "none" : menu->music.c_str(),
                dvd_menu_length_text(*menu).c_str());
    return change ? kProjectChanged : 0;
}

/// Runs the script and button actions: script (print or set), start-script and add-button. Gives
/// kProjectChanged when the project must be saved, else the exit code.
int run_dvd_script_action(const Options& o, dvd::Project& project) {
    const auto& act = o.dvd_action;
    const auto& args = o.dvd_args;
    if (act == "script") {
        if (args.size() == 1) {
            const auto* script = project.find_script(find_dvd_script(project, args[0]));
            if (script == nullptr) {
                say("no script " + args[0]);
                return 1;
            }
            std::printf("%s", dvd::script_to_text(*script).c_str());
            return 0;
        }
        std::string text;
        if (args[1] == "-") {
            text.assign(std::istreambuf_iterator<char>(std::cin), std::istreambuf_iterator<char>());
        } else {
            std::ifstream in(args[1], std::ios::binary);
            if (!in) {
                say("cannot open " + args[1]);
                return 1;
            }
            text.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
        }
        auto id = set_dvd_script(project, args[0], text);
        if (!id.ok()) {
            say("" + id.error().message);
            return 1;
        }
        const auto* script = project.find_script(id.value());
        std::printf("script %llu  %s  %zu command(s)\n", static_cast<unsigned long long>(id.value()),
                    script->name.c_str(), script->commands.size());
        return kProjectChanged;
    }
    const u64 menu = find_dvd_menu(project, args[0]);
    if (menu == 0) {
        say("no menu " + args[0]);
        return 1;
    }
    if (act == "start-script") {
        const u64 script = args[1] == "none" ? 0 : find_dvd_script(project, args[1]);
        if (script == 0 && args[1] != "none") {
            say("no script " + args[1]);
            return 1;
        }
        project.find_menu(menu)->start_script = script;
        return kProjectChanged;
    }
    std::string link_text;
    for (usize i = 1; i < args.size(); ++i) {
        link_text += (i > 1 ? " " : "") + args[i];
    }
    auto link = dvd::link_from_text(link_text);
    if (!link.ok()) {
        say("" + link.error().message);
        return 1;
    }
    if (!project.link_valid(link.value())) {
        say("the link goes to a part that is not in the project: " + link_text);
        return 1;
    }
    const std::string label = o.dvd_name.empty() ? dvd_link_name(project, link.value()) : o.dvd_name;
    const u64 button = add_menu_button(project, menu, label, link.value());
    std::printf("button %llu  %s\n", static_cast<unsigned long long>(button), label.c_str());
    return kProjectChanged;
}

}  // namespace

/// Prints the menus, titles, playlists and scripts of a DVD project with their ids.
void print_parts(const dvd::Project& p) {
    for (const auto& m : p.menus) {
        usize buttons = 0;
        for (const auto& page : m.pages) {
            buttons += dvd::page_buttons(page).size();
        }
        std::printf("menu %llu  %s  %zu page(s), %zu button(s)\n", static_cast<unsigned long long>(m.id),
                    m.name.c_str(), m.pages.size(), buttons);
        if (const auto* start = p.find_script(m.start_script)) {
            std::printf("  start script %llu  %s\n", static_cast<unsigned long long>(start->id), start->name.c_str());
        }
    }
    for (const auto& t : p.titles) {
        std::printf("title %llu  %s  %zu clip(s)\n", static_cast<unsigned long long>(t.id), t.name.c_str(),
                    t.clips.size());
        for (const auto& c : t.chapters) {
            std::printf("  chapter %llu  %s  %s\n", static_cast<unsigned long long>(c.id),
                        format_dvd_time(c.time).c_str(), c.name.c_str());
        }
    }
    for (const auto& l : p.playlists) {
        std::printf("playlist %llu  %s  %zu title(s)\n", static_cast<unsigned long long>(l.id), l.name.c_str(),
                    l.titles.size());
    }
    for (const auto& s : p.scripts) {
        std::printf("script %llu  %s  %zu command(s)\n", static_cast<unsigned long long>(s.id), s.name.c_str(),
                    s.commands.size());
    }
}

/// Prints one line for each issue.
int print_issues(const std::vector<dvd::Issue>& issues) {
    for (const auto& issue : issues) {
        std::printf("%s: %s\n", issue.severity == dvd::Severity::error ? "error" : "warning", issue.message.c_str());
    }
    if (issues.empty()) {
        std::printf("No problems\n");
    }
    return dvd::has_errors(issues) ? 2 : 0;
}

/// Runs the action of the options. A new title gets a button on the main menu.
int edit_video_project(const Options& o, dvd::Project& project) {
    const auto& act = o.dvd_action;
    const auto& args = o.dvd_args;
    if (act == "menu") {
        return run_dvd_menu_action(o, project);
    }
    if (act == "script" || act == "start-script" || act == "add-button") {
        return run_dvd_script_action(o, project);
    }
    const u64 main_menu = project.menus.empty() ? 0 : project.menus.front().id;
    if (act == "add-title") {
        const std::filesystem::path video = args[0];
        const std::string name = o.dvd_name.empty() ? video.stem().string() : o.dvd_name;
        const u64 id = dvd::add_video_title(project, name, video.string());
        if (main_menu != 0) {
            add_menu_button(project, main_menu, name, {dvd::LinkKind::title, id});
        }
        std::printf("title %llu  %s\n", static_cast<unsigned long long>(id), name.c_str());
    } else if (act == "add-slideshow") {
        const std::string name = o.dvd_name.empty() ? std::string("Slideshow") : o.dvd_name;
        const u64 id = dvd::add_slideshow(project, name, args);
        if (main_menu != 0) {
            add_menu_button(project, main_menu, name, {dvd::LinkKind::title, id});
        }
        std::printf("title %llu  %s  %zu picture(s)\n", static_cast<unsigned long long>(id), name.c_str(), args.size());
    } else if (act == "add-chapter" || act == "scenes") {
        const u64 title = find_dvd_title(project, args[0]);
        if (title == 0) {
            say("no title " + args[0]);
            return 1;
        }
        if (act == "scenes") {
            const u64 menu = add_scene_menu(project, title);
            if (main_menu != 0) {
                add_menu_button(project, main_menu, "Scenes", {dvd::LinkKind::menu, menu});
            }
            std::printf("menu %llu  %s\n", static_cast<unsigned long long>(menu),
                        project.find_menu(menu)->name.c_str());
        } else {
            const auto time = parse_dvd_time(args[1]);
            if (!time) {
                say("not a time: " + args[1]);
                return 1;
            }
            const u64 chapter = dvd::add_chapter(project, title, *time, o.dvd_name);
            std::printf("chapter %llu  %s\n", static_cast<unsigned long long>(chapter), format_dvd_time(*time).c_str());
        }
    }
    return kProjectChanged;
}

}  // namespace dc::dub::cli
