// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/base/file_bytes.hpp>
#include <deckcast/dub/dvd_author.hpp>
#include <deckcast/dub/dvd_image.hpp>
#include <deckcast/dub/vcd_project.hpp>
#include <deckcast/dvd/project_file.hpp>

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cmath>
#include <map>
#include <utility>

namespace dc::dub {
namespace {

using nlohmann::json;

/// The name of the field with the settings in the project file.
constexpr const char* kSettingsField = "vcd";
/// The name of a Super Video CD in the project file. The other kind is "vcd".
constexpr const char* kSuperName = "svcd";

/// Tells if a link is that of a page button: Previous, Next or Back.
bool is_page_link(dvd::LinkKind kind) noexcept {
    return kind == dvd::LinkKind::previous_page || kind == dvd::LinkKind::next_page ||
           kind == dvd::LinkKind::parent_menu;
}

/// Changes a side of a rectangle (0 to 1) into the units of a screen area (0 to 255).
u8 area_side(double side) noexcept {
    return static_cast<u8>(std::lround(std::clamp(side, 0.0, 1.0) * 255.0));
}

/// Changes the time without a key into whole seconds.
s32 wait_seconds_of(s64 ticks) noexcept {
    return static_cast<s32>(std::max<s64>(0, ticks + dvd::kTicksPerSecond / 2) / dvd::kTicksPerSecond);
}

/// Makes the lists of a disc. A list of a Video CD has no memory: it cannot go back to "the menu that was shown". Thus
/// a title gets one list for each menu page that starts it, and that list knows the page to go back to.
class ListBuilder {
public:
    /// Keeps the project and the plan, whose pages must be complete.
    ListBuilder(const dvd::Project& project, VcdDiscPlan& plan) : p_(project), plan_(plan) {}

    /// Makes all lists that the viewer can get to. The first list is the first play.
    void run();

private:
    /// What a list shows.
    enum class Kind : u8 {
        page,      ///< A page of a menu.
        title,     ///< A title from its start or from a chapter.
        playlist,  ///< One title of a playlist.
        end,       ///< The end of the disc.
    };
    /// A list to make. Two links to the same node share one list.
    struct Node {
        Kind kind{Kind::end};  ///< What the list shows.
        u64 id{0};             ///< The menu, the title or the playlist.
        u32 index{0};          ///< The page of the menu, or the index in the playlist.
        u64 chapter{0};        ///< The chapter of a title, or 0.
        VcdMenuPage caller;    ///< The menu page that started the title or the playlist (menu 0: none).
        /// Orders the nodes for the map by all fields.
        friend auto operator<=>(const Node&, const Node&) = default;
    };
    using Target = std::optional<u32>;

    /// Gives the list of a node, and puts a new node in the queue.
    u32 list_of(const Node& node);
    /// Gives the list of a page of a menu, or nothing when the page is not there.
    Target page_list(u64 menu, u32 page);
    /// Gives the menu with a button that goes to a menu, or the first menu.
    [[nodiscard]] VcdMenuPage parent_of(u64 menu) const;
    /// Gives the list to go to when a title or a playlist is done and it must go back.
    Target after_title(const Node& from);
    /// Gives the list that a link of a node goes to.
    Target follow(const dvd::Link& link, const Node& from);
    /// Gives the play item of a title from its start or from a chapter.
    [[nodiscard]] vcd::PlayRef track_ref(u64 title, u64 chapter) const;
    /// Makes the list of a menu page.
    vcd::ControlList make_page(const Node& node);
    /// Makes the list of a title.
    vcd::ControlList make_title(const Node& node);
    /// Makes the list of one title of a playlist.
    vcd::ControlList make_playlist(const Node& node);

    const dvd::Project& p_;
    VcdDiscPlan& plan_;
    std::map<Node, u32> known_;
    std::vector<Node> queue_;
};

/// Looks for the node first. The number of a list is its place in the queue.
u32 ListBuilder::list_of(const Node& node) {
    const auto [it, added] = known_.try_emplace(node, static_cast<u32>(queue_.size()));
    if (added) {
        queue_.push_back(node);
    }
    return it->second;
}

/// Checks the page number.
ListBuilder::Target ListBuilder::page_list(u64 menu, u32 page) {
    const auto* m = p_.find_menu(menu);
    if (m == nullptr || page >= m->pages.size()) {
        return std::nullopt;
    }
    return list_of({Kind::page, menu, page, 0, {}});
}

/// Looks at the buttons of all other menus.
VcdMenuPage ListBuilder::parent_of(u64 menu) const {
    for (const auto& m : p_.menus) {
        for (u32 page = 0; page < m.pages.size() && m.id != menu; ++page) {
            for (const auto& item : m.pages[page].items) {
                const auto* b = item.button();
                if (b != nullptr && b->link.kind == dvd::LinkKind::menu && b->link.target == menu) {
                    return {m.id, page};
                }
            }
        }
    }
    return {p_.menus.empty() ? 0 : p_.menus.front().id, 0};
}

/// Goes to the menu that started the title, else to the first menu, else to the next title, else to the end.
ListBuilder::Target ListBuilder::after_title(const Node& from) {
    if (from.caller.menu != 0) {
        return page_list(from.caller.menu, from.caller.page);
    }
    if (!p_.menus.empty()) {
        return page_list(p_.menus.front().id, 0);
    }
    for (usize i = 0; from.kind == Kind::title && i + 1 < p_.titles.size(); ++i) {
        if (p_.titles[i].id == from.id) {
            return list_of({Kind::title, p_.titles[i + 1].id, 0, 0, {}});
        }
    }
    return list_of({});
}

/// A title that a menu page starts keeps that page as its caller, and gives it to the titles after it.
ListBuilder::Target ListBuilder::follow(const dvd::Link& link, const Node& from) {
    const bool menu = from.kind == Kind::page;
    const VcdMenuPage caller = menu ? VcdMenuPage{from.id, from.index} : from.caller;
    switch (link.kind) {
        case dvd::LinkKind::none:
        case dvd::LinkKind::script: return std::nullopt;
        case dvd::LinkKind::menu: return page_list(link.target, link.page);
        case dvd::LinkKind::title:
        case dvd::LinkKind::chapter: {
            if (p_.find_title(link.target) == nullptr) {
                return std::nullopt;
            }
            // A chapter at the start of the title is the title.
            const bool chapter = track_ref(link.target, link.chapter).kind == vcd::PlayRef::Kind::entry;
            return list_of({Kind::title, link.target, 0, chapter ? link.chapter : u64{0}, caller});
        }
        case dvd::LinkKind::playlist: {
            const auto* playlist = p_.find_playlist(link.target);
            if (playlist == nullptr || playlist->titles.empty()) {
                return std::nullopt;
            }
            return list_of({Kind::playlist, link.target, 0, 0, caller});
        }
        case dvd::LinkKind::previous_page:
            return menu && from.index > 0 ? page_list(from.id, from.index - 1) : std::nullopt;
        case dvd::LinkKind::next_page: return menu ? page_list(from.id, from.index + 1) : std::nullopt;
        case dvd::LinkKind::parent_menu:
        case dvd::LinkKind::calling_menu: {
            if (!menu) {
                return after_title(from);
            }
            const VcdMenuPage parent = parent_of(from.id);
            return page_list(parent.menu, parent.page);
        }
        case dvd::LinkKind::loop: return list_of(from);
        case dvd::LinkKind::stop: return list_of({});
    }
    return std::nullopt;
}

/// The entries of a track are the chapters after its start.
vcd::PlayRef ListBuilder::track_ref(u64 title, u64 chapter) const {
    const auto at = std::find_if(p_.titles.begin(), p_.titles.end(), [title](const dvd::Title& t) {
        /// Compares the id of one title.
        return t.id == title;
    });
    vcd::PlayRef ref{vcd::PlayRef::Kind::track, static_cast<u32>(at - p_.titles.begin()), 0};
    u32 entry = 0;
    for (const auto& c : at->chapters) {
        entry += c.time > 0 ? 1 : 0;
        if (c.id == chapter && c.time > 0) {
            ref.kind = vcd::PlayRef::Kind::entry;
            ref.entry = entry;
        }
    }
    return ref;
}

/// Makes a selection list, or a play list when no button of the page has a number.
vcd::ControlList ListBuilder::make_page(const Node& node) {
    const auto& menu = *p_.find_menu(node.id);
    const auto& page = menu.pages[node.index];
    const auto item = std::find(plan_.pages.begin(), plan_.pages.end(), VcdMenuPage{node.id, node.index});
    const vcd::PlayRef ref{vcd::PlayRef::Kind::segment, static_cast<u32>(item - plan_.pages.begin()), 0};

    vcd::ControlList list;
    list.previous.list = follow({dvd::LinkKind::previous_page}, node);
    list.next.list = follow({dvd::LinkKind::next_page}, node);
    if (node.id != p_.menus.front().id) {
        list.back.list = follow({dvd::LinkKind::parent_menu}, node);
    }
    vcd::SelectionList selection;
    selection.item = ref;
    for (const auto& i : page.items) {
        const auto* b = i.button();
        if (b == nullptr || !vcd_button_has_number(*b)) {
            continue;
        }
        const auto target = follow(b->link, node);
        selection.choices.push_back(
            {target,
             {area_side(i.rect.left), area_side(i.rect.top), area_side(i.rect.right), area_side(i.rect.bottom)}});
    }
    const bool ends = menu.end_action.kind != dvd::LinkKind::loop && menu.end_action.kind != dvd::LinkKind::none;
    const Target timeout = ends ? follow(menu.end_action, node) : std::nullopt;
    const s32 wait = timeout ? wait_seconds_of(menu.timeout) : vcd::kNoEnd;
    if (selection.choices.empty()) {
        // A play list goes to its next list after the wait.
        if (timeout && !list.next.list) {
            list.next.list = timeout;
        }
        list.body = vcd::PlayList{{ref}, wait, 0, 0};
        return list;
    }
    selection.by_default.list = selection.choices.front().list;
    selection.timeout.list = timeout;
    selection.wait = wait;
    // A menu that moves plays again and again, unless it has a timeout.
    selection.plays = timeout || !vcd_page_moves(menu, node.index) ? 1 : 0;
    list.body = std::move(selection);
    return list;
}

/// Next goes to the end action, because a player also takes this link after the title. Previous starts the title again.
vcd::ControlList ListBuilder::make_title(const Node& node) {
    const auto& title = *p_.find_title(node.id);
    vcd::ControlList list;
    list.body = vcd::PlayList{{track_ref(node.id, node.chapter)}, 0, 0, 0};
    list.next.list = title.end_action.kind == dvd::LinkKind::none ? after_title(node) : follow(title.end_action, node);
    Node start = node;
    start.chapter = 0;
    list.previous.list = list_of(start);
    list.back.list = after_title(node);
    return list;
}

/// Next and Previous go through the titles of the playlist.
vcd::ControlList ListBuilder::make_playlist(const Node& node) {
    const auto& playlist = *p_.find_playlist(node.id);
    vcd::ControlList list;
    if (p_.find_title(playlist.titles[node.index]) == nullptr) {
        list.body = vcd::EndList{};
        return list;
    }
    list.body = vcd::PlayList{{track_ref(playlist.titles[node.index], 0)}, 0, 0, 0};
    Node other = node;
    if (node.index + 1 < playlist.titles.size()) {
        other.index = node.index + 1;
        list.next.list = list_of(other);
    } else {
        other.index = 0;
        list.next.list = playlist.end_action.kind == dvd::LinkKind::none   ? after_title(node)
                         : playlist.end_action.kind == dvd::LinkKind::loop ? Target(list_of(other))
                                                                           : follow(playlist.end_action, node);
    }
    other.index = node.index > 0 ? node.index - 1 : 0;
    list.previous.list = list_of(other);
    list.back.list = after_title(node);
    return list;
}

/// Starts with the first play, the first menu or the first title, then makes the lists in the queue until no new list
/// comes.
void ListBuilder::run() {
    Target first = follow(p_.first_play, {});
    if (!first && !p_.menus.empty()) {
        first = page_list(p_.menus.front().id, 0);
    }
    if (!first && !p_.titles.empty()) {
        first = list_of({Kind::title, p_.titles.front().id, 0, 0, {}});
    }
    for (usize i = 0; i < queue_.size(); ++i) {
        const Node node = queue_[i];  // A copy: the queue can move when a list adds nodes.
        vcd::ControlList list;
        switch (node.kind) {
            case Kind::page: list = make_page(node); break;
            case Kind::title: list = make_title(node); break;
            case Kind::playlist: list = make_playlist(node); break;
            case Kind::end: list.body = vcd::EndList{}; break;
        }
        plan_.disc.lists.push_back(std::move(list));
    }
}

/// Tells if a project needs playback control.
bool needs_lists(const dvd::Project& p) {
    return !p.menus.empty() || !p.playlists.empty() || p.first_play.kind != dvd::LinkKind::none ||
           std::any_of(p.titles.begin(), p.titles.end(), [](const dvd::Title& t) {
               /// Tells if a title goes to another part at its end.
               return t.end_action.kind != dvd::LinkKind::none && t.end_action.kind != dvd::LinkKind::calling_menu;
           });
}

/// Adds the problems that only a Video CD has: scripts and buttons that do nothing.
void check_menus(const dvd::Project& p, std::vector<dvd::Issue>& issues) {
    using dvd::LinkKind;
    using dvd::Severity;
    /// Adds an error for a link to a script.
    auto no_script = [&](const dvd::Link& link, u64 part, u64 item, const std::string& what) {
        if (link.kind == LinkKind::script) {
            issues.push_back({Severity::error, part, item, what + " runs a script. A Video CD has no scripts"});
        }
    };
    no_script(p.first_play, 0, 0, "The first play");
    for (const auto& m : p.menus) {
        const std::string name = "The menu \"" + m.name + "\"";
        no_script(m.end_action, m.id, 0, "The end action of " + name);
        if (m.start_script != 0) {
            issues.push_back({Severity::error, m.id, 0, name + " has a start script. A Video CD has no scripts"});
        }
        for (const auto& page : m.pages) {
            for (const auto& item : page.items) {
                const auto* b = item.button();
                if (b == nullptr) {
                    continue;
                }
                no_script(b->link, m.id, item.id, name + ": the button \"" + b->label + "\"");
                if (b->link.kind == LinkKind::none) {
                    issues.push_back({Severity::warning, m.id, item.id,
                                      name + ": the button \"" + b->label + "\" has no link, so it gets no number"});
                }
            }
        }
    }
    for (const auto& t : p.titles) {
        no_script(t.end_action, t.id, 0, "The end action of the title \"" + t.name + "\"");
    }
    for (const auto& l : p.playlists) {
        no_script(l.end_action, l.id, 0, "The end action of the playlist \"" + l.name + "\"");
    }
}

}  // namespace

/// Uses the DVD project with a 4:3 picture, which is the picture of a Video CD.
VcdProject new_vcd_project(std::string name, vcd::DiscKind kind, dvd::VideoStandard standard) {
    VcdProject project;
    project.content = dvd::new_project(std::move(name), standard, dvd::Aspect::standard);
    project.settings.kind = kind;
    return project;
}

/// Adds the settings to the JSON of core.
Result<std::string> vcd_project_to_json(const VcdProject& project) {
    json j = json::parse(dvd::project_to_json(project.content), nullptr, false);
    if (!j.is_object()) {
        return fail(ErrorCode::internal, "The project could not be changed into JSON");
    }
    const auto& s = project.settings;
    j[kSettingsField] = {{"kind", s.kind == vcd::DiscKind::super_video_cd ? kSuperName : "vcd"},
                         {"album", s.album},
                         {"cdi_player", s.cdi_player},
                         {"video_kbps", s.video_kbps},
                         {"files", s.files}};
    return j.dump(2) + "\n";
}

/// Core reads the menus and the titles, and ignores the settings.
Result<VcdProject> vcd_project_from_json(std::string_view text) {
    auto content = dvd::project_from_json(text);
    if (!content.ok()) {
        return content.error();
    }
    VcdProject project{std::move(content).value(), {}};
    const json j = json::parse(text, nullptr, false);
    const auto at = j.find(kSettingsField);
    if (at == j.end()) {
        return project;
    }
    try {
        auto& s = project.settings;
        s.kind =
            at->value("kind", std::string()) == kSuperName ? vcd::DiscKind::super_video_cd : vcd::DiscKind::video_cd;
        s.album = at->value("album", s.album);
        s.cdi_player = at->value("cdi_player", s.cdi_player);
        s.video_kbps = at->value("video_kbps", s.video_kbps);
        s.files = at->value("files", s.files);
    } catch (const json::exception& e) {
        return fail(ErrorCode::parse, std::string("The Video CD settings of the project are not correct: ") + e.what());
    }
    return project;
}

/// Makes the text first.
Result<void> write_vcd_project(const std::filesystem::path& file, const VcdProject& project) {
    auto text = vcd_project_to_json(project);
    if (!text.ok()) {
        return text.error();
    }
    return write_file_atomic(file, std::string_view(text.value()));
}

/// Reads the text, then the project.
Result<VcdProject> read_vcd_project(const std::filesystem::path& file) {
    auto text = read_text_file(file);
    if (!text.ok()) {
        return text.error();
    }
    return vcd_project_from_json(text.value());
}

/// A link to nothing and a page button have no number.
bool vcd_button_has_number(const dvd::ButtonItem& button) noexcept {
    return button.link.kind != dvd::LinkKind::none && button.link.kind != dvd::LinkKind::script &&
           !is_page_link(button.link.kind);
}

/// Looks for a video background, music or a video in the page.
bool vcd_page_moves(const dvd::Menu& menu, u32 page) {
    return dvd_is_video_file(menu.background) || !menu.music.empty() ||
           (page < menu.pages.size() && dvd_page_has_videos(menu.pages[page]));
}

/// Counts the buttons of each page from 1, in the order of the items.
dvd::Project numbered_vcd_menus(const dvd::Project& content) {
    dvd::Project out = content;
    for (auto& menu : out.menus) {
        for (auto& page : menu.pages) {
            u32 number = 0;
            for (auto& item : page.items) {
                if (auto* b = item.button(); b != nullptr && vcd_button_has_number(*b)) {
                    b->label = std::to_string(++number) + (b->label.empty() ? "" : "  " + b->label);
                }
            }
        }
    }
    return out;
}

/// Copies the titles and the pages, then makes the lists.
VcdDiscPlan plan_vcd_disc(const VcdProject& project) {
    const auto& p = project.content;
    VcdDiscPlan plan;
    plan.disc.kind = project.settings.kind;
    plan.disc.label = dvd_volume_label(p.name);
    plan.disc.album = project.settings.album;
    for (const auto& title : p.titles) {
        vcd::Track track;
        for (const auto& chapter : title.chapters) {
            if (chapter.time > 0) {
                track.entries.push_back(chapter.time);
            }
        }
        plan.disc.tracks.push_back(std::move(track));
    }
    if (needs_lists(p)) {
        for (const auto& menu : p.menus) {
            for (u32 page = 0; page < menu.pages.size(); ++page) {
                plan.pages.push_back({menu.id, page});
                plan.disc.segments.emplace_back();
            }
        }
        ListBuilder(p, plan).run();
    }
    return plan;
}

/// Runs the check of core on a copy, then the checks of a Video CD and of its disc model.
std::vector<dvd::Issue> check_vcd_project(const VcdProject& project) {
    // A Video CD without playback control plays its first track, so the warning about a DVD that waits is not correct.
    dvd::Project copy = project.content;
    if (copy.first_play.kind == dvd::LinkKind::none && copy.menus.empty() && !copy.titles.empty()) {
        copy.first_play = {dvd::LinkKind::title, copy.titles.front().id};
    }
    auto issues = dvd::check_project(copy);
    check_menus(project.content, issues);
    const auto& s = project.settings;
    if (s.kind == vcd::DiscKind::super_video_cd && (s.video_kbps < 500 || s.video_kbps > 2600)) {
        issues.push_back({dvd::Severity::error, 0, 0, "The video rate of a Super Video CD must be 500 to 2600 kbit/s"});
    }
    if (s.kind == vcd::DiscKind::video_cd && project.content.aspect == dvd::Aspect::widescreen) {
        issues.push_back({dvd::Severity::warning, 0, 0,
                          "A Video CD has 4:3 pictures only, so a 16:9 picture gets black bars at the top and the "
                          "bottom"});
    }
    if (dvd::has_errors(issues)) {
        return issues;  // The disc model needs links that are correct.
    }
    for (const auto& problem : vcd::check_disc(plan_vcd_disc(project).disc)) {
        issues.push_back({problem.level == vcd::Problem::Level::error ? dvd::Severity::error : dvd::Severity::warning,
                          0, 0, problem.text});
    }
    return issues;
}

}  // namespace dc::dub
