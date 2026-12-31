// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#pragma once

/// @file
/// The frame of the Dub window, on the main window of dc_app: the menu bar, the header with the Start link and the
/// Create, Copy, Burn, Explore and Convert tabs, the row of sub-tabs, the Devices and Jobs rail, and one content page
/// for each sub-tab. The start page is one of the pages. See docs/roadmap.md, "Interface plan".

#include <deckcast/app/main_window.hpp>
#include <deckcast/app/page.hpp>
#include <deckcast/ui/ui.hpp>

#include <deckcast/base/types.hpp>

#include <array>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace dc::dub::app {

/// The tabs of the header. The start page has no tab: the Start link in the header shows it.
enum class Tab { start, create, copy, burn, explore, convert };

/// The pages of the window: the start page and one page for each sub-tab.
enum class PageId {
    start,               ///< The start page.
    create_audio_cd,     ///< Create › Audio CD.
    create_dvd_menus,    ///< Create › DVD-Video menus.
    create_dvd_program,  ///< Create › DVD programming.
    create_sacd,         ///< Create › SACD master.
    create_dvd_audio,    ///< Create › DVD-Audio.
    create_data,         ///< Create › Data disc.
    create_video_cd,     ///< Create › Video CD.
    create_photo_cd,     ///< Create › Photo CD.
    create_floppy,       ///< Create › Floppy.
    create_image,        ///< Create › Image file.
    create_folder,       ///< Create › Folder.
    copy_disc,           ///< Copy › CD or DVD. The rip is on this page.
    copy_sacd,           ///< Copy › SACD image.
    copy_photo_cd,       ///< Copy › Photo CD.
    copy_capture,        ///< Copy › LaserDisc or tape.
    copy_floppy,         ///< Copy › Floppy.
    burn_disc,           ///< Burn › Disc or floppy.
    burn_usb,            ///< Burn › USB drive.
    explore_files,       ///< Explore › Files.
    explore_sessions,    ///< Explore › Sessions.
    explore_lost,        ///< Explore › Lost files.
    explore_checksums,   ///< Explore › Checksums.
    explore_forensic,    ///< Explore › Forensic image.
    explore_partitions,  ///< Explore › Partitions.
    convert_disc_image,  ///< Convert › Disc image.
    convert_audio,       ///< Convert › Audio files.
    convert_floppy,      ///< Convert › Floppy or disk image.
    convert_pictures,    ///< Convert › Pictures.
    convert_video,       ///< Convert › Video files.
};

/// The number of pages.
inline constexpr usize kPageCount = 30;

/// The number of tabs in the header.
inline constexpr usize kTabCount = 5;

/// The facts of one page.
struct PageInfo {
    PageId page;            ///< The page.
    Tab tab;                ///< The tab of the page.
    std::string_view key;   ///< The name of the page in the settings file, for example "copy-disc".
    std::string_view name;  ///< The text of the sub-tab, for example "CD or DVD".
    std::string_view plan;  ///< What the page will do and the roadmap milestone. Empty for a page that works.
};

/// The media groups of the sub-tabs, in their order in a row.
enum class MediaGroup {
    floppy,  ///< Floppies and disk images.
    cd,      ///< CDs.
    dvd,     ///< DVDs.
    any,     ///< Any media, or more than one kind.
};

/// Gives the media group of a page.
[[nodiscard]] MediaGroup media_group(PageId page) noexcept;

/// Gives the English name of a media group, for example "Floppy".
[[nodiscard]] std::string_view media_group_name(MediaGroup group) noexcept;

/// Gives the facts of all pages, in the order of the sub-tabs.
[[nodiscard]] const std::array<PageInfo, kPageCount>& page_infos() noexcept;

/// Gives the facts of a page.
[[nodiscard]] const PageInfo& info_of(PageId page) noexcept;

/// Finds a page from its key in the settings file. An unknown key gives no value.
[[nodiscard]] std::optional<PageId> page_from_key(std::string_view key) noexcept;

/// Gives the text of a tab, for example "Create".
[[nodiscard]] std::string_view tab_name(Tab tab) noexcept;

/// Gives the first page of a tab.
[[nodiscard]] PageId first_page(Tab tab) noexcept;

/// The program functions of the menus and of the start page. An empty function disables its command.
struct ShellActions {
    std::function<void()> new_file;            ///< File › New.
    std::function<void()> open;                ///< File › Open...
    std::function<void()> open_folder;         ///< File › Open folder...
    std::function<void()> save;                ///< File › Save.
    std::function<void()> save_as;             ///< File › Save as...
    std::function<void()> import_cue;          ///< File › Import CUE sheet...
    std::function<void()> database;            ///< Tools › Database... and the Database button.
    std::function<void()> menus;               ///< Tools › File manager menus...
    std::function<void()> forensic_mode;       ///< Tools › Forensic mode, and the Forensic mode button of the header.
    std::function<void()> ask_admin;           ///< Tools › Ask for administrator rights at start (Windows only).
    std::function<void(bool)> start_setting;   ///< The box "Show this page when Dub starts" changed.
    std::function<void(PageId)> page_changed;  ///< The user went to another page.
};

/// One row of the Devices rail.
struct DeviceRow {
    std::string name;    ///< The drive or the adapter, for example "E: TSSTcorp TS-L633C".
    std::string detail;  ///< The medium, for example "Audio CD · 8 tracks".
    PageId page;         ///< The page that a click on the row shows.
};

/// The frame of the window: the commands, the menus, the tabs, the rail and the empty pages. It owns no logic of the
/// pages. MainWindow derives from it, and the tests of a page use it alone.
class Shell : public dc::app::MainWindow, public dc::app::JobDisplay, private dc::app::Navigation {
public:
    /// Builds the frame into the root. show_start sets the box "Show this page when Dub starts".
    Shell(ui::Root& root, ShellActions actions, bool show_start, dc::app::Post post = {});

    /// Gives the content column of a page. The page owner puts its widgets in it.
    [[nodiscard]] ui::Stack& page(PageId page) { return pages_->page(static_cast<usize>(page)); }

    /// Shows a page, lights its tab and its sub-tab. It does not call page_changed.
    void show(PageId page);

    /// Gives the page on the screen.
    [[nodiscard]] PageId current() const noexcept { return static_cast<PageId>(current_page()); }

    /// Replaces the rows of the Devices rail.
    void set_devices(const std::vector<DeviceRow>& devices);

    /// Shows the job on the Jobs rail: a name, a state text and a fraction from 0 to 1. An empty
    /// name shows "No jobs".
    void show_job(const std::string& name, const std::string& state, f32 fraction) override;

    /// Shows forensic mode: the check mark of Tools › Forensic mode and the button in the header.
    void show_forensic_mode(bool on);

    /// Sets the check mark of Tools › Ask for administrator rights at start. Only Windows has the item.
    void set_ask_admin(bool on) noexcept { ask_admin_ = on; }

    /// Tells if the shell shows forensic mode.
    [[nodiscard]] bool forensic_mode() const noexcept { return forensic_mode_; }

    /// Gives the text of the Jobs rail, for the tests.
    [[nodiscard]] const std::string& job_text() const noexcept { return jobs_->job_text(); }

    /// Tells if the row of sub-tabs is on the screen. It shows while the pointer is over the tabs or the sub-tabs, or
    /// while the keyboard focus is in them, and hides a short time after.
    [[nodiscard]] bool sub_tabs_shown() const noexcept { return sub_tabs_open_; }

    /// Keeps the row of sub-tabs on the screen without the pointer, or lets it hide again. The screenshot mode uses it.
    void pin_sub_tabs(bool pin);

    /// Shows or hides the row of sub-tabs from the pointer and the focus. The frame calls it on each frame. Gives true
    /// when the row changed.
    bool update_sub_tabs(ui::Context& ctx);

private:
    /// Adds the commands of the File, View, Convert, Tools and Help menus.
    void add_commands();
    /// Makes the menu bar.
    void build_menu();
    /// Makes the header: the brand, the Start link, the tabs and the Database button.
    void build_header();
    /// Makes the row of sub-tabs of a tab, with the name of each media group.
    void build_sub_tabs(Tab tab);
    /// Makes the start page.
    void build_start(bool show_start);
    /// Goes to a page because of a click, and calls page_changed.
    void go(PageId page);
    /// Lights the tab and the sub-tab of the page.
    void page_shown(usize page) override;

    ShellActions actions_;
    std::array<ui::ToggleButton*, kTabCount> tabs_{};
    std::array<ui::Stack*, kTabCount> sub_bars_{};
    ui::Stack* header_{nullptr};            ///< The row of the brand and the tabs.
    ui::Button* forensic_button_{nullptr};  ///< "Forensic mode" in the header, visible while it is on.
    bool forensic_mode_{false};             ///< Forensic mode is on.
    bool ask_admin_{false};                 ///< Dub asks for administrator rights at the start.
    bool sub_tabs_open_{false};             ///< The row of sub-tabs is on the screen.
    bool sub_tabs_pinned_{false};           ///< The row of sub-tabs stays without the pointer.
    f64 hide_at_{-1.0};                     ///< The time to hide the row of sub-tabs, or -1.
    std::array<ui::ToggleButton*, kPageCount> sub_tabs_{};
    dc::app::PageStack* pages_{nullptr};
    ui::Stack* devices_{nullptr};
    dc::app::JobPanel* jobs_{nullptr};
};

}  // namespace dc::dub::app
