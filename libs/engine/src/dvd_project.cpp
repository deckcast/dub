// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/dub/dvd_project.hpp>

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

}  // namespace dc::dub
