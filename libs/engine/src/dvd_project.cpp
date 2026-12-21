// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/dub/dvd_project.hpp>
#include <deckcast/dvd/script_text.hpp>

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstdio>
#include <vector>

namespace dc::dub {
namespace {

/// The top of the button area, under the title box.
constexpr double kButtonsTop = 0.34;
/// The height of a text button.
constexpr double kButtonHeight = 0.08;
/// The step from one row of text buttons to the next.
constexpr double kRowStep = 0.11;
/// The rows of text buttons in a column.
constexpr usize kRows = kMenuButtonsPerPage / 2;
/// The row of the Previous, Back and Next buttons.
constexpr dvd::Rect kPreviousBox{0.12, 0.80, 0.32, 0.88};
/// The place of the Back button.
constexpr dvd::Rect kBackBox{0.40, 0.80, 0.60, 0.88};
/// The place of the Next button.
constexpr dvd::Rect kNextBox{0.68, 0.80, 0.88, 0.88};

/// Tells if a button moves between pages or menus (Previous, Next and Back), so that it does not take a place.
bool is_page_button(const dvd::ButtonItem& button) {
    const auto kind = button.link.kind;
    return kind == dvd::LinkKind::previous_page || kind == dvd::LinkKind::next_page ||
           kind == dvd::LinkKind::parent_menu;
}

/// Counts the buttons of a page that take a place.
usize placed_buttons(const dvd::MenuPage& page) {
    return static_cast<usize>(std::count_if(page.items.begin(), page.items.end(), [](const dvd::MenuItem& item) {
        /// Counts a button that is not a page button.
        return item.button() != nullptr && !is_page_button(*item.button());
    }));
}

/// Makes a text button item.
dvd::MenuItem text_button(dvd::Project& project, dvd::Rect rect, std::string label, dvd::Link link) {
    dvd::ButtonItem button;
    button.label = std::move(label);
    button.style = theme_button_style();
    button.link = link;
    return dvd::MenuItem{project.new_id(), rect, std::move(button)};
}

/// Makes a page with copies (new ids) of the title texts of another page.
dvd::MenuPage page_with_title_of(dvd::Project& project, const dvd::MenuPage& first) {
    dvd::MenuPage page;
    for (const auto& item : first.items) {
        const auto* text = std::get_if<dvd::TextItem>(&item.content);
        if (text != nullptr && text->title) {
            page.items.push_back(dvd::MenuItem{project.new_id(), item.rect, *text});
        }
    }
    return page;
}

/// Gives the place of the text button with an index on a page: two columns of four rows.
dvd::Rect text_button_place(usize index) {
    const usize column = index / kRows;
    const usize row = index % kRows;
    const double top = kButtonsTop + static_cast<double>(row) * kRowStep;
    const double left = column == 0 ? 0.12 : 0.52;
    return {left, top, left + 0.36, top + kButtonHeight};
}

/// Gives the place of the picture button with an index on a scene page: three columns of two rows.
dvd::Rect scene_button_place(usize index) {
    const usize column = index % 3;
    const usize row = index / 3;
    const double left = 0.12 + static_cast<double>(column) * 0.26;
    const double top = kButtonsTop + static_cast<double>(row) * 0.24;
    return {left, top, left + 0.24, top + 0.20};
}

/// Reads a whole decimal number that is not negative.
std::optional<s64> read_number(std::string_view text) {
    if (text.empty()) {
        return std::nullopt;
    }
    s64 value = 0;
    const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), value);
    if (error != std::errc{} || end != text.data() + text.size() || value < 0) {
        return std::nullopt;
    }
    return value;
}

}  // namespace

/// Uses the button text of the default theme.
dvd::TextStyle theme_button_style() {
    dvd::TextStyle style;
    style.font = "Arial";
    style.color = {240, 240, 240};
    style.bold = true;
    style.shadow = true;
    style.shadow_color = {16, 16, 16};
    return style;
}

/// Puts the button in the next free place, and adds a page with Previous and Next when the last page is full.
u64 add_menu_button(dvd::Project& project, u64 menu_id, std::string label, dvd::Link link) {
    auto* menu = project.find_menu(menu_id);
    if (menu == nullptr) {
        return 0;
    }
    if (menu->pages.empty()) {
        menu->pages.emplace_back();
    }
    usize used = placed_buttons(menu->pages.back());
    if (used >= kMenuButtonsPerPage) {
        auto next = page_with_title_of(project, menu->pages.front());
        next.items.push_back(text_button(project, kPreviousBox, "Previous", {dvd::LinkKind::previous_page}));
        auto next_button = text_button(project, kNextBox, "Next", {dvd::LinkKind::next_page});
        menu->pages.back().items.push_back(std::move(next_button));
        menu->pages.push_back(std::move(next));
        used = 0;
    }
    auto item = text_button(project, text_button_place(used), std::move(label), link);
    const u64 id = item.id;
    project.find_menu(menu_id)->pages.back().items.push_back(std::move(item));
    return id;
}

/// Makes the pages of picture buttons, then the page buttons of each page.
u64 add_scene_menu(dvd::Project& project, u64 title_id) {
    const auto* title = project.find_title(title_id);
    if (title == nullptr) {
        return 0;
    }
    const std::string title_name = title->name;
    const std::string picture = title->clips.empty() ? std::string{} : title->clips.front().path;
    const std::vector<dvd::Chapter> chapters = title->chapters;

    dvd::Menu menu;
    menu.id = project.new_id();
    menu.name = title_name + " Scenes";
    if (!project.menus.empty()) {
        menu.background = project.menus.front().background;
        menu.music = project.menus.front().music;
        menu.colors = project.menus.front().colors;
    }
    const usize pages = std::max<usize>(1, (chapters.size() + kScenesPerPage - 1) / kScenesPerPage);
    menu.pages.assign(pages, {});
    for (usize p = 0; p < pages; ++p) {
        auto& page = menu.pages[p];
        dvd::TextItem heading;
        heading.text = title_name + " - Scene Selection";
        heading.style = theme_button_style();
        heading.title = true;
        page.items.push_back(dvd::MenuItem{project.new_id(), kThemeTitleBox, heading});
        for (usize i = p * kScenesPerPage; i < std::min(chapters.size(), (p + 1) * kScenesPerPage); ++i) {
            dvd::ButtonItem button;
            button.label = chapters[i].name.empty() ? "Chapter " + std::to_string(i + 1) : chapters[i].name;
            button.style = theme_button_style();
            button.picture = picture;
            button.link = {dvd::LinkKind::chapter, title_id, 0, chapters[i].id};
            page.items.push_back(
                dvd::MenuItem{project.new_id(), scene_button_place(i - p * kScenesPerPage), std::move(button)});
        }
        if (p > 0) {
            page.items.push_back(text_button(project, kPreviousBox, "Previous", {dvd::LinkKind::previous_page}));
        }
        page.items.push_back(text_button(project, kBackBox, "Back", {dvd::LinkKind::parent_menu}));
        if (p + 1 < pages) {
            page.items.push_back(text_button(project, kNextBox, "Next", {dvd::LinkKind::next_page}));
        }
    }
    const u64 id = menu.id;
    project.menus.push_back(std::move(menu));
    return id;
}

/// Splits the text at the colons, reads the whole fields and the seconds with their fraction.
std::optional<s64> parse_dvd_time(std::string_view text) {
    std::vector<std::string_view> fields;
    usize start = 0;
    while (true) {
        const usize colon = text.find(':', start);
        fields.push_back(text.substr(start, colon == std::string_view::npos ? std::string_view::npos : colon - start));
        if (colon == std::string_view::npos) {
            break;
        }
        start = colon + 1;
    }
    if (fields.size() > 3) {
        return std::nullopt;
    }
    std::string_view seconds_text = fields.back();
    s64 millis = 0;
    if (const usize dot = seconds_text.find('.'); dot != std::string_view::npos) {
        std::string_view fraction = seconds_text.substr(dot + 1);
        if (fraction.empty() || fraction.size() > 3) {
            return std::nullopt;
        }
        const auto f = read_number(fraction);
        if (!f) {
            return std::nullopt;
        }
        millis = *f;
        for (usize i = fraction.size(); i < 3; ++i) {
            millis *= 10;
        }
        seconds_text = seconds_text.substr(0, dot);
    }
    const auto seconds = read_number(seconds_text);
    if (!seconds || (fields.size() > 1 && *seconds >= 60)) {
        return std::nullopt;
    }
    s64 total = *seconds;
    s64 scale = 60;
    for (usize i = fields.size() - 1; i-- > 0;) {
        const auto value = read_number(fields[i]);
        if (!value || (i > 0 && *value >= 60)) {
            return std::nullopt;
        }
        total += *value * scale;
        scale *= 60;
    }
    return total * dvd::kTicksPerSecond + millis * (dvd::kTicksPerSecond / 1000);
}

/// Rounds to milliseconds and writes hours, minutes, seconds and milliseconds.
std::string format_dvd_time(s64 ticks) {
    const bool negative = ticks < 0;
    const s64 millis = (std::abs(ticks) + dvd::kTicksPerSecond / 2000) / (dvd::kTicksPerSecond / 1000);
    const s64 seconds = millis / 1000;
    char text[48];
    std::snprintf(text, sizeof text, "%s%lld:%02lld:%02lld.%03lld", negative ? "-" : "",
                  static_cast<long long>(seconds / 3600), static_cast<long long>(seconds / 60 % 60),
                  static_cast<long long>(seconds % 60), static_cast<long long>(millis % 1000));
    return text;
}

/// Adds the parts in project order, then the links that need no target.
std::vector<DvdLinkChoice> dvd_link_choices(const dvd::Project& project, bool in_script) {
    std::vector<DvdLinkChoice> out{{"None", {}}};
    for (const auto& m : project.menus) {
        out.push_back({"Menu: " + m.name, {dvd::LinkKind::menu, m.id, 0, 0}});
    }
    for (const auto& t : project.titles) {
        out.push_back({"Title: " + t.name, {dvd::LinkKind::title, t.id, 0, 0}});
    }
    for (const auto& l : project.playlists) {
        out.push_back({"Playlist: " + l.name, {dvd::LinkKind::playlist, l.id, 0, 0}});
    }
    for (const auto& sc : project.scripts) {
        out.push_back({"Script: " + sc.name, {dvd::LinkKind::script, sc.id, 0, 0}});
    }
    out.push_back({"Parent menu", {dvd::LinkKind::parent_menu, 0, 0, 0}});
    if (!in_script) {
        out.push_back({"Previous page", {dvd::LinkKind::previous_page, 0, 0, 0}});
        out.push_back({"Next page", {dvd::LinkKind::next_page, 0, 0, 0}});
    }
    out.push_back({"Calling menu", {dvd::LinkKind::calling_menu, 0, 0, 0}});
    out.push_back({"Stop", {dvd::LinkKind::stop, 0, 0, 0}});
    return out;
}

/// Uses the names of the menus, titles, chapters, playlists and scripts; a part that is not there shows its id.
std::string dvd_link_name(const dvd::Project& project, const dvd::Link& link) {
    const auto id = std::to_string(link.target);
    switch (link.kind) {
        case dvd::LinkKind::none: return "None";
        case dvd::LinkKind::menu: {
            const auto* m = project.find_menu(link.target);
            return "Menu: " + (m != nullptr ? m->name : id) +
                   (link.page > 0 ? ", page " + std::to_string(link.page + 1) : "");
        }
        case dvd::LinkKind::title: {
            const auto* t = project.find_title(link.target);
            return "Title: " + (t != nullptr ? t->name : id);
        }
        case dvd::LinkKind::chapter: {
            const auto* t = project.find_title(link.target);
            if (t == nullptr) {
                return "Chapter of title " + id;
            }
            for (usize i = 0; i < t->chapters.size(); ++i) {
                if (t->chapters[i].id == link.chapter) {
                    return "Chapter " + std::to_string(i + 1) + " of " + t->name;
                }
            }
            return "Chapter of " + t->name;
        }
        case dvd::LinkKind::playlist: {
            const auto* l = project.find_playlist(link.target);
            return "Playlist: " + (l != nullptr ? l->name : id);
        }
        case dvd::LinkKind::script: {
            const auto* sc = project.find_script(link.target);
            return "Script: " + (sc != nullptr ? sc->name : id);
        }
        case dvd::LinkKind::parent_menu: return "Parent menu";
        case dvd::LinkKind::previous_page: return "Previous page";
        case dvd::LinkKind::next_page: return "Next page";
        case dvd::LinkKind::calling_menu: return "Calling menu";
        case dvd::LinkKind::loop: return "Loop";
        case dvd::LinkKind::stop: return "Stop";
    }
    return "None";
}

namespace {

/// Writes a value: a number, "rN" or "sN".
std::string operand_name(const dvd::Operand& o) {
    switch (o.kind) {
        case dvd::OperandKind::reg: return "r" + std::to_string(o.value);
        case dvd::OperandKind::system: return "s" + std::to_string(o.value);
        case dvd::OperandKind::value: break;
    }
    return std::to_string(o.value);
}

}  // namespace

/// Writes the operation in words and the link with its name.
std::string describe_dvd_command(const dvd::Project& project, const dvd::ScriptCommand& command) {
    if (const auto* a = std::get_if<dvd::AssignCommand>(&command)) {
        const auto reg = "r" + std::to_string(a->reg);
        const auto v = operand_name(a->value);
        switch (a->op) {
            case dvd::AssignOp::set: return "Set " + reg + " to " + v;
            case dvd::AssignOp::add: return "Add " + v + " to " + reg;
            case dvd::AssignOp::subtract: return "Subtract " + v + " from " + reg;
            case dvd::AssignOp::multiply: return "Multiply " + reg + " by " + v;
            case dvd::AssignOp::divide: return "Divide " + reg + " by " + v;
            case dvd::AssignOp::modulo: return "Set " + reg + " to the remainder of " + reg + " / " + v;
            case dvd::AssignOp::bit_and: return "Set " + reg + " to " + reg + " AND " + v;
            case dvd::AssignOp::bit_or: return "Set " + reg + " to " + reg + " OR " + v;
            case dvd::AssignOp::bit_xor: return "Set " + reg + " to " + reg + " XOR " + v;
            case dvd::AssignOp::random: return "Set " + reg + " to a random number from 1 to " + v;
        }
    }
    const auto& j = std::get<dvd::JumpCommand>(command);
    const auto target = "go to " + dvd_link_name(project, j.link);
    if (!j.when) {
        return "G" + target.substr(1);
    }
    static constexpr const char* kCompare[] = {"==", "!=", ">=", ">", "<=", "<", "&"};
    return "If " + operand_name(j.when->left) + " " + kCompare[static_cast<usize>(j.when->compare)] + " " +
           operand_name(j.when->right) + ", " + target;
}

/// Reads an id first, then compares the names.
u64 find_dvd_script(const dvd::Project& project, std::string_view key) {
    u64 id = 0;
    const auto [ptr, ec] = std::from_chars(key.data(), key.data() + key.size(), id);
    if (ec == std::errc{} && ptr == key.data() + key.size() && project.find_script(id) != nullptr) {
        return id;
    }
    for (const auto& sc : project.scripts) {
        if (sc.name == key) {
            return sc.id;
        }
    }
    return 0;
}

/// Parses first, so that a bad text leaves the project as it was.
Result<u64> set_dvd_script(dvd::Project& project, const std::string& name, std::string_view text) {
    auto commands = dvd::parse_script(text);
    if (!commands.ok()) {
        return commands.error();
    }
    u64 id = find_dvd_script(project, name);
    if (id == 0) {
        id = dvd::add_script(project, name);
    }
    project.find_script(id)->commands = std::move(commands.value());
    return id;
}

/// Takes "auto" as 0, else reads the time.
Result<void> set_dvd_menu_length(dvd::Menu& menu, std::string_view text) {
    if (text.empty() || text == "auto") {
        menu.length = 0;
        return {};
    }
    const auto time = parse_dvd_time(text);
    if (!time || *time <= 0) {
        return fail(ErrorCode::invalid_argument,
                    "The menu length must be auto or a time such as 0:30, not " + std::string(text));
    }
    menu.length = *time;
    return {};
}

/// Writes "auto" for 0, else the time.
std::string dvd_menu_length_text(const dvd::Menu& menu) {
    return menu.length > 0 ? format_dvd_time(menu.length) : std::string("auto");
}

}  // namespace dc::dub
