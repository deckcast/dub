// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/base/types.hpp>

#include "shell.hpp"

#include <algorithm>
#include <memory>
#include <utility>

namespace dc::dub::app {

namespace {

/// The facts of the pages, in the order of the sub-tabs.
constexpr std::array<PageInfo, kPageCount> kPages{{
    {PageId::start, Tab::start, "start", "Start", ""},
    {PageId::create_audio_cd, Tab::create, "create-audio-cd", "Audio CD", ""},
    {PageId::create_dvd_menus, Tab::create, "create-dvd-menus", "DVD-Video menus", ""},
    {PageId::create_dvd_program, Tab::create, "create-dvd-program", "DVD programming", ""},
    {PageId::create_sacd, Tab::create, "create-sacd", "SACD master", ""},
    {PageId::create_dvd_audio, Tab::create, "create-dvd-audio", "DVD-Audio", ""},
    {PageId::create_data, Tab::create, "create-data", "Data disc", ""},
    {PageId::create_video_cd, Tab::create, "create-video-cd", "Video CD", ""},
    {PageId::create_photo_cd, Tab::create, "create-photo-cd", "Photo CD", ""},
    {PageId::create_floppy, Tab::create, "create-floppy", "Floppy", ""},
    {PageId::create_image, Tab::create, "create-image", "Image file",
     "Open a disc image, see its sessions, tracks and files, and extract files. Convert › Disc image converts "
     "an image to other formats. Milestone 4 of the roadmap adds this page."},
    {PageId::create_folder, Tab::create, "create-folder", "Folder", ""},
    {PageId::copy_disc, Tab::copy, "copy-disc", "CD or DVD", ""},
    {PageId::copy_sacd, Tab::copy, "copy-sacd", "SACD image", ""},
    {PageId::copy_photo_cd, Tab::copy, "copy-photo-cd", "Photo CD", ""},
    {PageId::copy_capture, Tab::copy, "copy-capture", "LaserDisc or tape", ""},
    {PageId::copy_floppy, Tab::copy, "copy-floppy", "Floppy",
     "Copy a floppy to an image, to a flux file (SCP or KryoFlux stream) or to another disk, through a floppy "
     "drive, a Greaseweazle or a KryoFlux. Milestone 5 of the roadmap adds this page."},
    {PageId::burn_disc, Tab::burn, "burn-disc", "Disc or floppy", ""},
    {PageId::burn_usb, Tab::burn, "burn-usb", "USB drive", ""},
    {PageId::explore_files, Tab::explore, "explore-files", "Files", ""},
    {PageId::explore_sessions, Tab::explore, "explore-sessions", "Sessions",
     "See a map of the sessions and tracks of a disc and the unreadable sectors. Add a session, close a session, "
     "finalize the disc, or blank a rewritable disc. Milestone 4 of the roadmap adds this page."},
    {PageId::explore_lost, Tab::explore, "explore-lost", "Lost files",
     "Search free space and damaged areas for files by their headers, and recover them to another drive. Milestone 4 "
     "of the roadmap adds this page."},
    {PageId::explore_checksums, Tab::explore, "explore-checksums", "Checksums", ""},
    {PageId::explore_forensic, Tab::explore, "explore-forensic", "Forensic image", ""},
    {PageId::explore_partitions, Tab::explore, "explore-partitions", "Partitions", ""},
    {PageId::convert_disc_image, Tab::convert, "convert-disc-image", "Disc image", ""},
    {PageId::convert_audio, Tab::convert, "convert-audio", "Audio files", ""},
    {PageId::convert_floppy, Tab::convert, "convert-floppy", "Floppy or disk image",
     "Convert IMA, IMG, VFD, FLP, IMZ and VHD images, raw drive images, and SCP and KryoFlux flux files to sector "
     "images. Milestone 5 of the roadmap adds this page."},
    {PageId::convert_pictures, Tab::convert, "convert-pictures", "Pictures",
     "Convert Photo CD Image Pacs to PNG or TIFF at a selected size, and PNG or TIFF to Image Pacs. Milestone 10 of "
     "the roadmap adds this page."},
    {PageId::convert_video, Tab::convert, "convert-video", "Video files",
     "Convert video files, also older formats (MPEG-1 and MPEG-2, AVI, Bink and Smacker, QuickTime, RealMedia, ASF "
     "and WMV, FLV and DV), to MPEG-1 for Video CD, MPEG-2 for Super Video CD and DVD-Video, and other formats. "
     "Milestones 7 and 9 of the roadmap add this page."},
}};

/// The tabs of the header, in their order.
constexpr std::array<Tab, kTabCount> kTabs{Tab::create, Tab::copy, Tab::burn, Tab::explore, Tab::convert};

/// Gives the index of a tab in kTabs. Tab::start gives 0; the callers do not use it.
usize tab_index(Tab tab) noexcept {
    const auto it = std::find(kTabs.begin(), kTabs.end(), tab);
    return it == kTabs.end() ? 0 : static_cast<usize>(it - kTabs.begin());
}

/// The row of the brand and the tabs. It lets the shell show and hide the sub-tabs on each frame.
class Header final : public ui::Stack {
public:
    /// Makes the row. The shell must live longer than the row.
    explicit Header(Shell& shell) : ui::Stack(ui::Axis::horizontal, 8.0f), shell_(shell) {}

protected:
    /// Shows or hides the sub-tabs from the pointer.
    bool on_tick(ui::Context& ctx) override {
        const bool changed = ui::Stack::on_tick(ctx);
        return shell_.update_sub_tabs(ctx) || changed;
    }

private:
    Shell& shell_;
};

/// The media groups in the order of a row of sub-tabs.
constexpr std::array<MediaGroup, 4> kGroups{MediaGroup::floppy, MediaGroup::cd, MediaGroup::dvd, MediaGroup::any};

/// A thin vertical line between two groups of sub-tabs.
class GroupLine final : public ui::Widget {
protected:
    /// Gives 1 pixel of width and 22 pixels of height.
    ui::Size measure_content(ui::Context& /*ctx*/, ui::Size /*available*/) override { return {1.0f, 22.0f}; }
    /// Paints the line in the line color.
    void paint(ui::Painter& painter, ui::Context& ctx) const override {
        painter.fill_rect(bounds(), ctx.theme().colors.line_strong);
    }
};

/// The time in seconds that the sub-tabs stay after the pointer leaves the tabs.
constexpr f64 kSubTabsHideDelay = 0.4;

/// Tells if the pointer is over a widget or one of its children, or if the keyboard focus is in them.
bool pointer_or_focus_in(const ui::Widget& w) noexcept {
    if (!w.visible()) {
        return false;
    }
    if (w.hovered() || w.focused()) {
        return true;
    }
    for (const auto& child : w.children()) {
        if (pointer_or_focus_in(*child)) {
            return true;
        }
    }
    return false;
}

/// Gives the id of the command that shows a page, for example "page.copy-disc".
std::string page_command(PageId page) {
    return "page." + std::string(info_of(page).key);
}

/// Gives the id of the command that shows the first page of a tab, for example "tab.copy".
std::string tab_command(Tab tab) {
    std::string name(tab_name(tab));
    name.front() = static_cast<char>(name.front() - 'A' + 'a');
    return "tab." + name;
}

}  // namespace

/// Gives the table of the pages.
const std::array<PageInfo, kPageCount>& page_infos() noexcept {
    return kPages;
}

/// Gives the entry of the page. The table has the pages in the order of the enumeration.
const PageInfo& info_of(PageId page) noexcept {
    return kPages[static_cast<usize>(page)];
}

/// Compares the key with the key of each page.
std::optional<PageId> page_from_key(std::string_view key) noexcept {
    for (const auto& p : kPages) {
        if (p.key == key) {
            return p.page;
        }
    }
    return std::nullopt;
}

/// Gives the media group of each page: the media that the page makes, copies or converts.
MediaGroup media_group(PageId page) noexcept {
    switch (page) {
        case PageId::create_floppy:
        case PageId::copy_floppy:
        case PageId::convert_floppy: return MediaGroup::floppy;
        case PageId::create_audio_cd:
        case PageId::create_video_cd:
        case PageId::create_photo_cd:
        case PageId::copy_photo_cd:
        case PageId::convert_pictures: return MediaGroup::cd;
        case PageId::create_dvd_menus:
        case PageId::create_dvd_program:
        case PageId::create_dvd_audio: return MediaGroup::dvd;
        default: return MediaGroup::any;
    }
}

/// Gives the English name of the media group.
std::string_view media_group_name(MediaGroup group) noexcept {
    switch (group) {
        case MediaGroup::floppy: return "Floppy";
        case MediaGroup::cd: return "CD";
        case MediaGroup::dvd: return "DVD";
        case MediaGroup::any: return "Any";
    }
    return "Any";
}

/// Gives the English name of the tab.
std::string_view tab_name(Tab tab) noexcept {
    switch (tab) {
        case Tab::start: return "Start";
        case Tab::create: return "Create";
        case Tab::copy: return "Copy";
        case Tab::burn: return "Burn";
        case Tab::explore: return "Explore";
        case Tab::convert: return "Convert";
    }
    return "Start";
}

/// Gives the first page in the table with the tab.
PageId first_page(Tab tab) noexcept {
    for (const auto& p : kPages) {
        if (p.tab == tab) {
            return p.page;
        }
    }
    return PageId::start;
}

/// Makes the frame: the menu bar, the header, the sub-tab rows, the rail and the pages.
Shell::Shell(ui::Root& root, ShellActions actions, bool show_start, dc::app::Post post)
    : dc::app::MainWindow(root, std::move(post)), actions_(std::move(actions)) {
    add_commands();
    build_menu();
    build_header();
    // One row of sub-tabs for each tab. Only the row of the tab on the screen shows, and only while the pointer is over
    // the tabs or the sub-tabs (see update_sub_tabs).
    for (const Tab tab : kTabs) {
        build_sub_tabs(tab);
    }

    auto& body = add_body<ui::Stack>(ui::Axis::horizontal, 16.0f);
    body.set_padding(ui::Insets{20, 4, 20, 16}).set_align(ui::Align::stretch);

    // The rail: the devices and the jobs.
    auto& rail = body.emplace<ui::Stack>(ui::Axis::vertical, 12.0f);
    rail.set_fixed_size({210, 0});
    rail.set_align(ui::Align::stretch);
    auto& devices = rail.emplace<ui::Panel>("Devices");
    devices_ = &devices.set_body(std::make_unique<ui::Stack>(ui::Axis::vertical, 6.0f));
    devices_->set_padding(ui::Insets::all(8)).set_align(ui::Align::stretch);
    jobs_ = &rail.emplace<dc::app::JobPanel>();
    rail.emplace<ui::Spacer>();

    // The pages. Only the page on the screen is visible.
    pages_ = &body.emplace<dc::app::PageStack>();
    pages_->set_flex(1);
    for (usize i = 0; i < kPageCount; ++i) {
        pages_->add_page();
    }
    build_start(show_start);
    for (const auto& p : kPages) {
        if (!p.plan.empty()) {
            dc::app::fill_plan_page(page(p.page), std::string(tab_name(p.tab)) + " › " + std::string(p.name),
                                    std::string(p.plan), "This page is not ready. See docs/roadmap.md for the plan.");
        }
    }
    use_pages(*pages_);
    use_navigation(*this);
    show(PageId::start);
    set_devices({});
}

/// Makes a button for each page of the tab. A row with more than one media group names each group, with a line between
/// the groups.
void Shell::build_sub_tabs(Tab tab) {
    auto& bar = add_part<ui::Stack>(ui::Axis::horizontal, 6.0f);
    bar.set_padding(ui::Insets{20, 4, 20, 8}).set_align(ui::Align::center);
    const auto in_group = [tab](MediaGroup g) {
        return [tab, g](const PageInfo& p) { return p.tab == tab && media_group(p.page) == g; };
    };
    const auto groups = std::count_if(kGroups.begin(), kGroups.end(), [&](MediaGroup g) {
        return std::any_of(kPages.begin(), kPages.end(), in_group(g));
    });
    bool first = true;
    for (const MediaGroup g : kGroups) {
        bool started = false;
        for (const auto& p : kPages) {
            if (!in_group(g)(p)) {
                continue;
            }
            if (!started && groups > 1) {
                if (!first) {
                    bar.emplace<ui::Spacer>(0.0f).set_fixed_size({6, 0});
                    bar.emplace<GroupLine>();
                    bar.emplace<ui::Spacer>(0.0f).set_fixed_size({6, 0});
                }
                bar.emplace<ui::Label>(std::string(media_group_name(g)), ui::TextRole::caption);
            }
            started = true;
            first = false;
            auto& button = bar.emplace<ui::ToggleButton>(std::string(p.name));
            const PageId page = p.page;
            button.on_change([this, page](bool) { go(page); });
            sub_tabs_[static_cast<usize>(page)] = &button;
        }
    }
    bar.set_visible(false);
    sub_bars_[tab_index(tab)] = &bar;
}

/// Adds a command for each page and each tab, so that a hot key or a controller can show them.
void Shell::add_commands() {
    add_command({.id = "file.new", .label = "New", .hot_key = "Ctrl+N", .action = actions_.new_file});
    add_command({.id = "file.open", .label = "Open...", .hot_key = "Ctrl+O", .action = actions_.open});
    add_command({.id = "file.open_folder",
                 .label = "Open folder...",
                 .hot_key = "Ctrl+Shift+O",
                 .action = actions_.open_folder});
    add_command({.id = "file.save", .label = "Save", .hot_key = "Ctrl+S", .action = actions_.save});
    add_command({.id = "file.save_as", .label = "Save as...", .hot_key = "Ctrl+Shift+S", .action = actions_.save_as});
    add_command({.id = "file.import_cue", .label = "Import CUE sheet...", .action = actions_.import_cue});
    add_app_commands("Quit", "DeckCast Dub");
    for (const auto& p : kPages) {
        add_command({.id = page_command(p.page),
                     .label = p.page == PageId::start ? "Start page" : std::string(p.name) + "...",
                     .action = [this, page = p.page] { go(page); }});
    }
    for (const Tab tab : kTabs) {
        add_command({.id = tab_command(tab), .label = std::string(tab_name(tab)), .action = [this, tab] {
                         go(first_page(tab));
                     }});
    }
    add_command({.id = "tools.menus", .label = "File manager menus...", .action = actions_.menus});
    add_command({.id = "tools.database", .label = "Database...", .action = actions_.database});
    add_command(
        {.id = "tools.forensic_mode", .label = "Forensic mode", .action = actions_.forensic_mode, .checked = [this] {
             return forensic_mode_;
         }});
#if defined(_WIN32)
    add_command({.id = "tools.ask_admin",
                 .label = "Ask for administrator rights at start",
                 .action = actions_.ask_admin,
                 .checked = [this] { return ask_admin_; }});
#endif
}

/// Makes the File, View, Convert, Tools and Help menus. The Convert menu has one item for each Convert page.
void Shell::build_menu() {
    std::vector<dc::app::CommandMenuItem> view{page_command(PageId::start)};
    for (const Tab tab : kTabs) {
        view.emplace_back(tab_command(tab));
    }
    view.emplace_back("-");
    view.push_back(mode_menu());
    std::vector<dc::app::CommandMenuItem> convert;
    for (const auto& p : kPages) {
        if (p.tab == Tab::convert) {
            convert.emplace_back(page_command(p.page));
        }
    }
    std::vector<dc::app::CommandMenuItem> tools{page_command(PageId::explore_checksums), "tools.menus",
                                                "tools.database", "-", "tools.forensic_mode"};
#if defined(_WIN32)
    tools.emplace_back("tools.ask_admin");
#endif
    add_menus({
        {"File",
         {"file.new", "file.open", "file.open_folder", "-", "file.save", "file.save_as", "-", "file.import_cue", "-",
          "app.settings", "-", "app.exit"}},
        {"View", std::move(view)},
        {"Convert", std::move(convert)},
        {"Tools", std::move(tools)},
        {"Help", {"app.about"}},
    });
}

/// Makes the header row.
void Shell::build_header() {
    auto& header = add_part<Header>(*this);
    header.set_padding(ui::Insets{20, 12, 20, 4}).set_align(ui::Align::center);
    header_ = &header;
    header.emplace<ui::WordMark>("DeckCast Dub", 26.0f);
    header.emplace<ui::Spacer>(0.0f).set_fixed_size({16, 0});
    auto& start = header.emplace<ui::Button>("Start");
    start.set_tooltip("The start page");
    start.on_click([this] { go(PageId::start); });
    for (const Tab tab : kTabs) {
        auto& button = header.emplace<ui::ToggleButton>(std::string(tab_name(tab)));
        button.on_change([this, tab](bool) { go(first_page(tab)); });
        tabs_[tab_index(tab)] = &button;
    }
    header.emplace<ui::Spacer>();
    forensic_button_ = &header.emplace<ui::Button>("Forensic mode", ui::ButtonKind::primary);
    forensic_button_->set_tooltip(
        "Dub does not write to drives, and the system does not mount new drives. Click to "
        "turn it off");
    forensic_button_->on_click([this] { (void)commands().run("tools.forensic_mode"); });
    forensic_button_->set_visible(false);
    auto& database = header.emplace<ui::Button>("Database...");
    database.on_click([this] { (void)commands().run("tools.database"); });
    database.set_enabled(commands().enabled("tools.database"));
}

/// Shows the header button. The menu reads the state when it opens.
void Shell::show_forensic_mode(bool on) {
    forensic_mode_ = on;
    forensic_button_->set_visible(on);
    relayout();
}

/// Makes the start page: the three tasks, the devices with a suggestion, and the setting.
void Shell::build_start(bool show_start) {
    auto& page = this->page(PageId::start);
    page.emplace<ui::Label>("What do you want to do?", ui::TextRole::display);

    struct Task {
        Tab tab;
        const char* text;
    };
    const std::array<Task, kTabCount> tasks{{
        {Tab::create, "Master a CD, author a DVD, build a data disc or a floppy, or start from a folder."},
        {Tab::copy,
         "Copy a CD, DVD, SACD image, Photo CD or floppy to files, to another disc, or both. Verify the copy."},
        {Tab::burn, "Write an image or a Dub project to a CD, DVD, BD or floppy, or to USB drives."},
        {Tab::explore, "Open a disc, drive or image and change it. Find deleted files, hidden sessions and lost data."},
        {Tab::convert, "Convert a disc image to another container with checksum files, or convert media files."},
    }};
    auto& row = page.emplace<ui::Grid>(2, 16.0f);
    for (const auto& task : tasks) {
        auto& card = row.emplace<ui::Panel>(std::string(tab_name(task.tab)));
        card.set_flex(1);
        auto& body = card.set_body(std::make_unique<ui::Stack>(ui::Axis::vertical, 10.0f));
        body.set_padding(ui::Insets::all(12)).set_align(ui::Align::stretch);
        auto& text = body.emplace<ui::Label>(task.text, ui::TextRole::caption);
        text.set_wrap(true);
        auto& subs = body.emplace<ui::Grid>(3, 6.0f);
        for (const auto& p : kPages) {
            if (p.tab == task.tab) {
                auto& sub = subs.emplace<ui::Button>(std::string(p.name));
                const PageId target = p.page;
                sub.on_click([this, target] { go(target); });
            }
        }
        body.emplace<ui::Spacer>();
        auto& open = body.emplace<ui::Button>("Open " + std::string(tab_name(task.tab)), ui::ButtonKind::primary);
        const Tab tab = task.tab;
        open.on_click([this, tab] { go(first_page(tab)); });
    }

    auto& setting = page.emplace<ui::Stack>(ui::Axis::horizontal, 12.0f);
    setting.set_align(ui::Align::center);
    auto& box = setting.emplace<ui::CheckBox>("Show this page when Dub starts", show_start);
    box.on_change([this](bool on) {
        if (actions_.start_setting) {
            actions_.start_setting(on);
        }
    });
    setting.emplace<ui::Label>("When it is off, Dub opens the last page that you used.", ui::TextRole::caption);
    page.emplace<ui::Spacer>();
}

/// Shows the page of the page stack. The number of a page is its place in the enumeration.
void Shell::show(PageId page) {
    show_page(static_cast<usize>(page));
}

/// Turns off the tabs and the sub-tabs of the other pages. The start page has no tab.
void Shell::page_shown(usize page) {
    for (usize i = 0; i < kPageCount; ++i) {
        if (sub_tabs_[i] != nullptr) {
            sub_tabs_[i]->set_on(i == page);
        }
    }
    for (const Tab tab : kTabs) {
        const bool on = tab == kPages[page].tab;
        tabs_[tab_index(tab)]->set_on(on);
        sub_bars_[tab_index(tab)]->set_visible(sub_tabs_open_ && on);
    }
}

/// Pins the row: it shows at once and stays. Unpinned, the next frame hides it when the pointer is not over it.
void Shell::pin_sub_tabs(bool pin) {
    sub_tabs_pinned_ = pin;
    if (pin) {
        sub_tabs_open_ = true;
        show(current());
    }
}

/// Opens the row of sub-tabs while the pointer or the focus is in the tabs or the sub-tabs. When they leave, it asks
/// for a tick after the delay and then hides the row, so that the row does not flicker when the pointer moves from
/// the tabs to the sub-tabs.
bool Shell::update_sub_tabs(ui::Context& ctx) {
    const Tab tab = info_of(current()).tab;
    const bool inside = sub_tabs_pinned_ || (header_ != nullptr && pointer_or_focus_in(*header_)) ||
                        pointer_or_focus_in(*sub_bars_[tab_index(tab)]);
    bool open = sub_tabs_open_;
    if (inside) {
        open = true;
        hide_at_ = -1.0;
    } else if (sub_tabs_open_) {
        if (hide_at_ < 0.0) {
            hide_at_ = ctx.now() + kSubTabsHideDelay;
        }
        if (ctx.now() >= hide_at_) {
            open = false;
            hide_at_ = -1.0;
        } else {
            ctx.request_tick_at(hide_at_);
        }
    }
    if (open == sub_tabs_open_) {
        return false;
    }
    sub_tabs_open_ = open;
    sub_bars_[tab_index(tab)]->set_visible(open);
    relayout();
    return true;
}

/// Shows the page and tells the owner.
void Shell::go(PageId page) {
    show(page);
    if (actions_.page_changed) {
        actions_.page_changed(page);
    }
}

/// Makes one button for each device. With no devices, the rail says so.
void Shell::set_devices(const std::vector<DeviceRow>& devices) {
    devices_->clear_children();
    if (devices.empty()) {
        devices_->emplace<ui::Label>("No drives found", ui::TextRole::caption);
    }
    for (const auto& d : devices) {
        auto& button = devices_->emplace<ui::Button>(d.name);
        button.set_tooltip(d.detail);
        const PageId target = d.page;
        button.on_click([this, target] { go(target); });
        if (!d.detail.empty()) {
            devices_->emplace<ui::Label>(d.detail, ui::TextRole::small);
        }
    }
    relayout();
}

/// Shows the job in the panel of the rail.
void Shell::show_job(const std::string& name, const std::string& state, f32 fraction) {
    jobs_->show_job(name, state, fraction);
    relayout();
}

}  // namespace dc::dub::app
