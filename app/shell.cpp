// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/base/types.hpp>

#include "shell.hpp"

#include <algorithm>
#include <memory>
#include <utility>

namespace dc::dub::app {

namespace {

/// The index of the Tools menu in the menu bar (File, View, Convert, Tools, Help).
constexpr usize kToolsMenu = 3;
/// The index of Forensic mode in the Tools menu (after Checksums, File manager menus, Database and a separator).
constexpr usize kForensicItem = 4;

/// The facts of the pages, in the order of the sub-tabs.
constexpr std::array<PageInfo, kPageCount> kPages{{
    {Page::start, Tab::start, "start", "Start", ""},
    {Page::create_audio_cd, Tab::create, "create-audio-cd", "Audio CD", ""},
    {Page::create_dvd_menus, Tab::create, "create-dvd-menus", "DVD-Video menus",
     "Design DVD menus that Dub draws itself: pages, buttons, highlights, themes, titles and chapters, with a "
     "preview that operates like a DVD player. Milestone 7 of the roadmap adds this page."},
    {Page::create_dvd_program, Tab::create, "create-dvd-program", "DVD programming",
     "Program the DVD navigation: registers, pre- and post-commands and button commands, as blocks or as "
     "text. Milestone 7 of the roadmap adds this page."},
    {Page::create_data, Tab::create, "create-data", "Data disc", ""},
    {Page::create_photo_cd, Tab::create, "create-photo-cd", "Photo CD", ""},
    {Page::create_floppy, Tab::create, "create-floppy", "Floppy", ""},
    {Page::create_image, Tab::create, "create-image", "Image file",
     "Open a disc image, see its sessions, tracks and files, and extract files. Convert › Disc image converts "
     "an image to other formats. Milestone 4 of the roadmap adds this page."},
    {Page::create_folder, Tab::create, "create-folder", "Folder", ""},
    {Page::copy_disc, Tab::copy, "copy-disc", "CD or DVD", ""},
    {Page::copy_sacd, Tab::copy, "copy-sacd", "SACD image", ""},
    {Page::copy_photo_cd, Tab::copy, "copy-photo-cd", "Photo CD", ""},
    {Page::copy_floppy, Tab::copy, "copy-floppy", "Floppy",
     "Copy a floppy to an image, to a flux file (SCP or KryoFlux stream) or to another disk, through a floppy "
     "drive, a Greaseweazle or a KryoFlux. Milestone 5 of the roadmap adds this page."},
    {Page::burn_disc, Tab::burn, "burn-disc", "Disc or floppy", ""},
    {Page::burn_usb, Tab::burn, "burn-usb", "USB drive", ""},
    {Page::explore_files, Tab::explore, "explore-files", "Files", ""},
    {Page::explore_sessions, Tab::explore, "explore-sessions", "Sessions",
     "See a map of the sessions and tracks of a disc and the unreadable sectors. Add a session, close a session, "
     "finalize the disc, or blank a rewritable disc. Milestone 4 of the roadmap adds this page."},
    {Page::explore_lost, Tab::explore, "explore-lost", "Lost files",
     "Search free space and damaged areas for files by their headers, and recover them to another drive. Milestone 4 "
     "of the roadmap adds this page."},
    {Page::explore_checksums, Tab::explore, "explore-checksums", "Checksums", ""},
    {Page::explore_forensic, Tab::explore, "explore-forensic", "Forensic image", ""},
    {Page::explore_partitions, Tab::explore, "explore-partitions", "Partitions", ""},
    {Page::convert_disc_image, Tab::convert, "convert-disc-image", "Disc image", ""},
    {Page::convert_audio, Tab::convert, "convert-audio", "Audio files", ""},
    {Page::convert_floppy, Tab::convert, "convert-floppy", "Floppy or disk image",
     "Convert IMA, IMG, VFD, FLP, IMZ and VHD images, raw drive images, and SCP and KryoFlux flux files to sector "
     "images. Milestone 5 of the roadmap adds this page."},
    {Page::convert_pictures, Tab::convert, "convert-pictures", "Pictures",
     "Convert Photo CD Image Pacs to PNG or TIFF at a selected size, and PNG or TIFF to Image Pacs. Milestone 10 of "
     "the roadmap adds this page."},
    {Page::convert_video, Tab::convert, "convert-video", "Video files",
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

/// The outer column of the window. It gives the keys that no widget used to the shell, for the
/// shortcuts of the File menu.
class Frame final : public ui::Stack {
public:
    /// Makes the column. The shell must live longer than the frame.
    explicit Frame(Shell& shell) : ui::Stack(ui::Axis::vertical, 0.0f), shell_(shell) {}

protected:
    /// Gives the key to the shell.
    bool on_key(ui::Context& /*ctx*/, const ui::KeyEvent& event) override { return shell_.handle_key(event); }
    /// Shows or hides the sub-tabs from the pointer.
    bool on_tick(ui::Context& ctx) override { return shell_.update_sub_tabs(ctx); }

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

/// Gives a menu item that calls an action, disabled when the action is empty.
ui::MenuItem command(std::string text, const std::function<void()>& action, std::string shortcut = {}) {
    ui::MenuItem item(std::move(text), action, std::move(shortcut));
    item.enabled = static_cast<bool>(action);
    return item;
}

}  // namespace

/// Gives the table of the pages.
const std::array<PageInfo, kPageCount>& page_infos() noexcept {
    return kPages;
}

/// Gives the entry of the page. The table has the pages in the order of the enumeration.
const PageInfo& info_of(Page page) noexcept {
    return kPages[static_cast<usize>(page)];
}

/// Compares the key with the key of each page.
std::optional<Page> page_from_key(std::string_view key) noexcept {
    for (const auto& p : kPages) {
        if (p.key == key) {
            return p.page;
        }
    }
    return std::nullopt;
}

/// Gives the media group of each page: the media that the page makes, copies or converts.
MediaGroup media_group(Page page) noexcept {
    switch (page) {
        case Page::create_floppy:
        case Page::copy_floppy:
        case Page::convert_floppy: return MediaGroup::floppy;
        case Page::create_audio_cd:
        case Page::create_photo_cd:
        case Page::copy_photo_cd:
        case Page::convert_pictures: return MediaGroup::cd;
        case Page::create_dvd_menus:
        case Page::create_dvd_program: return MediaGroup::dvd;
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
Page first_page(Tab tab) noexcept {
    for (const auto& p : kPages) {
        if (p.tab == tab) {
            return p.page;
        }
    }
    return Page::start;
}

/// Makes the frame: the menu bar, the header, the sub-tab rows, the rail and the pages.
Shell::Shell(ui::Root& root, ShellActions actions, bool show_start) : root_(root), actions_(std::move(actions)) {
    auto& frame = root_.set_content(std::make_unique<Frame>(*this));
    frame.set_align(ui::Align::stretch);
    build_menu(frame);
    build_header(frame);

    // One row of sub-tabs for each tab. Only the row of the tab on the screen shows, and only while the pointer is over
    // the tabs or the sub-tabs (see update_sub_tabs).
    for (const Tab tab : kTabs) {
        auto& bar = frame.emplace<ui::Stack>(ui::Axis::horizontal, 6.0f);
        bar.set_padding(ui::Insets{20, 4, 20, 8}).set_align(ui::Align::center);
        // The pages of the tab by media group. A row with more than one group names each group, with a line
        // between the groups.
        usize groups = 0;
        for (const MediaGroup g : kGroups) {
            if (std::any_of(kPages.begin(), kPages.end(),
                            [&](const PageInfo& p) { return p.tab == tab && media_group(p.page) == g; })) {
                ++groups;
            }
        }
        bool first = true;
        for (const MediaGroup g : kGroups) {
            bool started = false;
            for (const auto& p : kPages) {
                if (p.tab != tab || media_group(p.page) != g) {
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
                const Page page = p.page;
                button.on_change([this, page](bool) { go(page); });
                sub_tabs_[static_cast<usize>(page)] = &button;
            }
        }
        bar.set_visible(false);
        sub_bars_[tab_index(tab)] = &bar;
    }

    auto& body = frame.emplace<ui::Stack>(ui::Axis::horizontal, 16.0f);
    body.set_padding(ui::Insets{20, 4, 20, 16}).set_align(ui::Align::stretch);
    body.set_flex(1);

    // The rail: the devices and the jobs.
    auto& rail = body.emplace<ui::Stack>(ui::Axis::vertical, 12.0f);
    rail.set_fixed_size({210, 0});
    rail.set_align(ui::Align::stretch);
    auto& devices = rail.emplace<ui::Panel>("Devices");
    devices_ = &devices.set_body(std::make_unique<ui::Stack>(ui::Axis::vertical, 6.0f));
    devices_->set_padding(ui::Insets::all(8)).set_align(ui::Align::stretch);
    auto& jobs = rail.emplace<ui::Panel>("Jobs");
    auto& job = jobs.set_body(std::make_unique<ui::Stack>(ui::Axis::vertical, 6.0f));
    job.set_padding(ui::Insets::all(8)).set_align(ui::Align::stretch);
    job_name_ = &job.emplace<ui::Label>("No jobs", ui::TextRole::caption);
    job_state_ = &job.emplace<ui::Label>("", ui::TextRole::small);
    job_bar_ = &job.emplace<ui::ProgressBar>(0.0f);
    job_state_->set_visible(false);
    job_bar_->set_visible(false);
    rail.emplace<ui::Spacer>();

    // The pages. Only the page on the screen is visible.
    for (const auto& p : kPages) {
        auto& column = body.emplace<ui::Stack>(ui::Axis::vertical, 12.0f);
        column.set_align(ui::Align::stretch);
        column.set_flex(1);
        column.set_visible(false);
        pages_[static_cast<usize>(p.page)] = &column;
    }
    build_start(show_start);
    for (const auto& p : kPages) {
        if (!p.plan.empty()) {
            build_plan(p.page);
        }
    }
    show(Page::start);
    set_devices({});
}

/// Makes the File, View, Convert, Tools and Help menus. The Convert menu has one item for each Convert page.
void Shell::build_menu(ui::Stack& frame) {
    std::vector<ui::MenuTitle> menus;
    menus.emplace_back("File", std::vector<ui::MenuItem>{
                                   command("New", actions_.new_file, "Ctrl+N"),
                                   command("Open...", actions_.open, "Ctrl+O"),
                                   command("Open folder...", actions_.open_folder, "Ctrl+Shift+O"),
                                   ui::MenuItem::separator(),
                                   command("Save", actions_.save, "Ctrl+S"),
                                   command("Save as...", actions_.save_as, "Ctrl+Shift+S"),
                                   ui::MenuItem::separator(),
                                   command("Import CUE sheet...", actions_.import_cue),
                                   ui::MenuItem::separator(),
                                   command("Quit", actions_.quit, "Ctrl+Q"),
                               });
    std::vector<ui::MenuItem> view;
    view.push_back(command("Start page", [this] { go(Page::start); }));
    for (const Tab tab : kTabs) {
        view.push_back(command(std::string(tab_name(tab)), [this, tab] { go(first_page(tab)); }));
    }
    menus.emplace_back("View", std::move(view));
    std::vector<ui::MenuItem> convert;
    for (const auto& p : kPages) {
        if (p.tab == Tab::convert) {
            const Page page = p.page;
            convert.push_back(command(std::string(p.name) + "...", [this, page] { go(page); }));
        }
    }
    menus.emplace_back("Convert", std::move(convert));
    std::vector<ui::MenuItem> tools{
        command("Checksums...", [this] { go(Page::explore_checksums); }),
        command("File manager menus...", actions_.menus),
        command("Database...", actions_.database),
        ui::MenuItem::separator(),
        command("Forensic mode", actions_.forensic_mode),
    };
#if defined(_WIN32)
    tools.push_back(command("Ask for administrator rights at start", actions_.ask_admin));
#endif
    menus.emplace_back("Tools", std::move(tools));
    menus.emplace_back("Help", std::vector<ui::MenuItem>{command("About DeckCast Dub", actions_.about)});
    menu_bar_ = &frame.emplace<ui::MenuBar>(std::move(menus));
}

/// Makes the header row.
void Shell::build_header(ui::Stack& frame) {
    auto& header = frame.emplace<ui::Stack>(ui::Axis::horizontal, 8.0f);
    header.set_padding(ui::Insets{20, 12, 20, 4}).set_align(ui::Align::center);
    header_ = &header;
    header.emplace<ui::WordMark>("DeckCast Dub", 26.0f);
    header.emplace<ui::Spacer>(0.0f).set_fixed_size({16, 0});
    start_link_ = &header.emplace<ui::Button>("Start");
    start_link_->set_tooltip("The start page");
    start_link_->on_click([this] { go(Page::start); });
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
    forensic_button_->on_click([this] {
        if (actions_.forensic_mode) {
            actions_.forensic_mode();
        }
    });
    forensic_button_->set_visible(false);
    auto& database = header.emplace<ui::Button>("Database...");
    database.on_click([this] {
        if (actions_.database) {
            actions_.database();
        }
    });
    database.set_enabled(static_cast<bool>(actions_.database));
}

/// Sets the check mark of Tools › Forensic mode (menu 3, item 4) and shows the header button.
void Shell::set_forensic_mode(bool on) {
    forensic_mode_ = on;
    (void)menu_bar_->set_item_checked(kToolsMenu, kForensicItem, on);
    forensic_button_->set_visible(on);
    relayout();
}

/// Sets the check mark of the item after Forensic mode, which only Windows has.
void Shell::set_ask_admin(bool on) {
#if defined(_WIN32)
    (void)menu_bar_->set_item_checked(kToolsMenu, kForensicItem + 1, on);
#else
    (void)on;
#endif
}

/// Makes the start page: the three tasks, the devices with a suggestion, and the setting.
void Shell::build_start(bool show_start) {
    auto& page = this->page(Page::start);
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
                const Page target = p.page;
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

/// Makes a page with its name and the text of its plan.
void Shell::build_plan(Page page) {
    const auto& info = info_of(page);
    auto& column = this->page(page);
    column.emplace<ui::Label>(std::string(tab_name(info.tab)) + " › " + std::string(info.name), ui::TextRole::heading);
    auto& plan = column.emplace<ui::Label>(std::string(info.plan), ui::TextRole::body);
    plan.set_wrap(true);
    column.emplace<ui::Label>("This page is not ready. See docs/roadmap.md for the plan.", ui::TextRole::caption);
    column.emplace<ui::Spacer>();
}

/// Makes the page visible and the other pages hidden, and lights the tab and the sub-tab.
void Shell::show(Page page) {
    current_ = page;
    const auto& info = info_of(page);
    for (usize i = 0; i < kPageCount; ++i) {
        pages_[i]->set_visible(i == static_cast<usize>(page));
        if (sub_tabs_[i] != nullptr) {
            sub_tabs_[i]->set_on(i == static_cast<usize>(page));
        }
    }
    for (const Tab tab : kTabs) {
        tabs_[tab_index(tab)]->set_on(tab == info.tab);
        sub_bars_[tab_index(tab)]->set_visible(sub_tabs_open_ && tab == info.tab);
    }
    relayout();
}

/// Pins the row: it shows at once and stays. Unpinned, the next frame hides it when the pointer is not over it.
void Shell::pin_sub_tabs(bool pin) {
    sub_tabs_pinned_ = pin;
    if (pin) {
        sub_tabs_open_ = true;
        show(current_);
    }
}

/// Opens the row of sub-tabs while the pointer or the focus is in the tabs or the sub-tabs. When they leave, it asks
/// for a tick after the delay and then hides the row, so that the row does not flicker when the pointer moves from
/// the tabs to the sub-tabs.
bool Shell::update_sub_tabs(ui::Context& ctx) {
    const Tab tab = info_of(current_).tab;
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
void Shell::go(Page page) {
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
        const Page target = d.page;
        button.on_click([this, target] { go(target); });
        if (!d.detail.empty()) {
            devices_->emplace<ui::Label>(d.detail, ui::TextRole::small);
        }
    }
    relayout();
}

/// Shows the name, the state and the bar, or "No jobs".
void Shell::set_job(const std::string& name, const std::string& state, f32 fraction) {
    const bool busy = !name.empty();
    job_name_->set_text(busy ? name : std::string("No jobs"));
    job_state_->set_text(state);
    job_state_->set_visible(busy && !state.empty());
    job_bar_->set_progress(std::clamp(fraction, 0.0f, 1.0f));
    job_bar_->set_visible(busy);
    relayout();
}

/// Calls the action of a File menu shortcut. The keys are the same on all systems: the backend maps
/// Command on macOS to Control.
bool Shell::handle_key(const ui::KeyEvent& event) {
    if (event.type != ui::KeyType::down || (event.modifiers & ui::mod_control) == 0) {
        return false;
    }
    const bool shift = (event.modifiers & ui::mod_shift) != 0;
    const std::function<void()>* action = nullptr;
    switch (event.character) {
        case 'n': action = shift ? nullptr : &actions_.new_file; break;
        case 'o': action = shift ? &actions_.open_folder : &actions_.open; break;
        case 's': action = shift ? &actions_.save_as : &actions_.save; break;
        case 'q': action = shift ? nullptr : &actions_.quit; break;
        default: break;
    }
    if (action == nullptr || !*action) {
        return false;
    }
    (*action)();
    return true;
}

/// Asks the root for a new layout and a repaint.
void Shell::relayout() {
    root_.context().invalidate_layout();
    root_.context().invalidate();
}

}  // namespace dc::dub::app
