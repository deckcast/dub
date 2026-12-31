// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

// deckcast-dub: the window program of DeckCast Dub.
//
// dc::app::Application reads the common options: --version, --licenses, --screenshot FILE, --dark and --light. With
// --screenshot, the program draws the window with the demo disc during a rip into a PNG file, and stops.
//
// Options of Dub:
//   --demo              Use the demo disc in place of the CD drives.
//   --database-dialog   With --screenshot: draw the dialog "Connect to a database?" in place of the rip.
//   --start-page        With --screenshot: draw the start page in place of the rip.
//   --sacd-image FILE   Open an SACD image on the page Copy › SACD image.
//   --capture FILE      Open a LaserDisc or tape capture on Copy › LaserDisc or tape.
//   --photo-cd-image F  Open a Photo CD image (CUE, BIN or ISO) on the page Copy › Photo CD.
//   --photo-cd-pictures D  Add the pictures of a folder on the page Create › Photo CD.
//   --burn-cue FILE     Open a CUE sheet on the page Burn › Disc or floppy.
//   --cd-project FILE   Open a CD project (.dubcd), import a CUE sheet or add an audio file on the page Create ›
//                       Audio CD.
//   --dvd-project FILE  Open a DVD project (.dubdvd) on the page Create › DVD-Video menus.
//   --dvd-preview       With --dvd-project: start the preview.
//   --vcd-project FILE  Open a Video CD project (.dubvcd) on the page Create › Video CD.
//   --vcd-preview       With --vcd-project: start the preview.
//   --convert-image F   Open a disc image on the page Convert › Disc image.
//   --explore-image F   Open a disc image on the page Explore › Files.
//   --sector-map FILE   With --screenshot: open a floppy image on Create › Floppy, or a disc image on Convert › Disc
//                       image, and draw its "Sector map" window with the middle track side or cell selected.
//   --sector-view N     With --sector-map: show view N of the list (for a disc: 0 the disc, 1 the grid).
//   --sector-layer N    With --sector-map: color by layer N (0 sector state, 1 tracks, 2 files).
//   --sector-angle N    With --sector-map: take angle N of a disc with DPM data (0 measured, 1 estimated).
//   --partitions        With --screenshot: draw the page Explore › Partitions with the demo USB stick and a pending
//                       resize.
//   --convert-audio P   Add an audio file or the audio files of a folder on the page Convert › Audio files.
//   --checksums P...    Add files and folders on the page Explore › Checksums: all the arguments after it. When
//                       all are checksum files, the page checks them at once. The file manager menus use it.
//   --convert P...      Open one disc image on Convert › Disc image, or add audio files and folders on Convert ›
//                       Audio files: all the arguments after it. The file manager menus use it.
//   --gather ID P...    As --checksums (ID "checksums") or --convert (ID "convert"), for Windows Explorer, which starts
//                       one process for each selected item. The first process collects the items of the others; the
//                       others stop at once.
//   --no-elevate        Windows: do not start again with the UAC prompt (the elevated restart adds it).

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <deque>
#include <filesystem>
#include <functional>
#include <iterator>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <deckcast/app/application.hpp>
#include <deckcast/base/path.hpp>
#include <deckcast/base/process.hpp>
#include <deckcast/db/profile.hpp>
#include <deckcast/dub/file_manager_menus.hpp>
#include <deckcast/dub/file_types.hpp>
#include <deckcast/dub/floppy_image.hpp>
#include <deckcast/dub/image_formats.hpp>
#include <deckcast/dub/version.hpp>
#include <deckcast/ui/ui.hpp>
#include <deckcast/ui/window.hpp>

#include "about_info.hpp"
#include "app_settings.hpp"
#include "disc_source.hpp"
#include "main_window.hpp"
#include "sector_map_dialog.hpp"
#include "sector_map_view.hpp"

namespace {

namespace ui = dc::ui;
namespace app = dc::dub::app;

/// The command-line options.
struct Args {
    bool demo{false};
    bool database_dialog{false};
    bool start_page{false};
    std::string sacd_image;
    std::string convert_image;
    std::string explore_image;
    std::string sector_map;  ///< --sector-map: the image whose sector map the screenshot shows.
    int sector_view{0};      ///< --sector-view: the view of the sector map list.
    int sector_layer{0};     ///< --sector-layer: the layer of the "Color by" list.
    int sector_angle{0};     ///< --sector-angle: the choice of the "Angle" list.
    bool partitions{false};  ///< --partitions: the screenshot shows Explore › Partitions.
    std::string convert_audio;
    std::string capture;  ///< --capture: the LaserDisc or tape capture to open.
    std::string photo_cd_image;
    std::string photo_cd_pictures;
    std::string burn_cue;
    std::string cd_project;
    std::string dvd_project;              ///< --dvd-project: the DVD project to open.
    bool dvd_preview{false};              ///< --dvd-preview: start the preview of the DVD project.
    std::string vcd_project;              ///< --vcd-project: the Video CD project to open.
    bool vcd_preview{false};              ///< --vcd-preview: start the preview of the Video CD project.
    std::string menu_action;              ///< "checksums" for --checksums, "convert" for --convert, or empty.
    std::vector<std::string> menu_items;  ///< The items of --checksums, --convert or --gather.
    bool gather{false};                   ///< --gather: collect the items of other processes first.
    bool no_elevate{false};               ///< --no-elevate: no UAC prompt at the start.
};

/// An option that turns something on.
struct Flag {
    std::string_view option;
    bool Args::*value;
};

/// An option with a text after it.
struct TextOption {
    std::string_view option;
    std::string Args::*value;
};

/// An option with a number after it.
struct NumberOption {
    std::string_view option;
    int Args::*value;
};

constexpr Flag kFlags[] = {{"--no-elevate", &Args::no_elevate},          {"--demo", &Args::demo},
                           {"--partitions", &Args::partitions},          {"--start-page", &Args::start_page},
                           {"--dvd-preview", &Args::dvd_preview},        {"--vcd-preview", &Args::vcd_preview},
                           {"--database-dialog", &Args::database_dialog}};

constexpr TextOption kTexts[] = {{"--sacd-image", &Args::sacd_image},
                                 {"--capture", &Args::capture},
                                 {"--photo-cd-image", &Args::photo_cd_image},
                                 {"--photo-cd-pictures", &Args::photo_cd_pictures},
                                 {"--burn-cue", &Args::burn_cue},
                                 {"--cd-project", &Args::cd_project},
                                 {"--dvd-project", &Args::dvd_project},
                                 {"--vcd-project", &Args::vcd_project},
                                 {"--convert-image", &Args::convert_image},
                                 {"--explore-image", &Args::explore_image},
                                 {"--sector-map", &Args::sector_map},
                                 {"--convert-audio", &Args::convert_audio}};

constexpr NumberOption kNumbers[] = {{"--sector-view", &Args::sector_view},
                                     {"--sector-layer", &Args::sector_layer},
                                     {"--sector-angle", &Args::sector_angle}};

/// Reads an option of Dub, and its value from rest. Gives false when Dub does not know the option, or when it has no
/// value.
bool read_option(Args& a, const std::string& option, dc::app::Arguments& rest) {
    const auto is_option = [&option](const auto& entry) { return entry.option == option; };
    if (const auto flag = std::ranges::find_if(kFlags, is_option); flag != std::end(kFlags)) {
        a.*(flag->value) = true;
        return true;
    }
    if (option == "--checksums" || option == "--convert") {
        a.menu_action = option.substr(2);
    } else {
        const auto text = std::ranges::find_if(kTexts, is_option);
        const auto number = std::ranges::find_if(kNumbers, is_option);
        const bool known = option == "--gather" || text != std::end(kTexts) || number != std::end(kNumbers);
        const auto value = known ? rest.next() : std::nullopt;
        if (!value) {
            return false;
        }
        if (text != std::end(kTexts)) {
            a.*(text->value) = *value;
            return true;
        }
        if (number != std::end(kNumbers)) {
            a.*(number->value) = std::atoi(value->c_str());
            return true;
        }
        a.gather = true;
        a.menu_action = *value;
    }
    // These options take all the arguments after them.
    while (auto item = rest.next()) {
        a.menu_items.push_back(std::move(*item));
    }
    return true;
}

/// Gives the paths of the menu items.
std::vector<std::filesystem::path> menu_items(const Args& a) {
    std::vector<std::filesystem::path> items;
    for (const auto& c : a.menu_items) {
        items.push_back(dc::path_from_utf8(c));
    }
    return items;
}

/// Tells if a file name has the extension of a disc image that Convert › Disc image opens.
bool is_disc_image_name(const std::filesystem::path& file) {
    return dc::dub::is_disc_image_file(file);
}

/// Shows the page of a menu item with its items: Explore › Checksums for "checksums"; for "convert", Convert › Disc
/// image for one disc image, else Convert › Audio files. A check of checksum files starts at once. With wait, the
/// function waits for the worker of the page after each step and runs the posted results (the screenshot mode).
void open_menu_items(app::MainWindow& window, const Args& a, const std::function<void()>& wait) {
    const auto items = menu_items(a);
    if (a.menu_action == "convert") {
        if (items.size() == 1 && is_disc_image_name(items.front())) {
            window.show(app::PageId::convert_disc_image);
            window.convert_image_page().open_image(items.front());
            if (wait) {
                window.convert_image_page().wait_for_worker();
                wait();
            }
        } else {
            window.show(app::PageId::convert_audio);
            window.convert_audio_page().add_files(items);
        }
        return;
    }
    auto& page = window.checksum_page();
    window.show(app::PageId::explore_checksums);
    page.add_items(items);
    if (wait) {
        page.wait_for_worker();
        wait();
    }
    if (page.mode() == app::ChecksumPage::Mode::check || wait) {
        page.start();
        if (wait) {
            page.wait_for_worker();
            wait();
        }
    }
}

/// Opens a project on the page of a disc with menus. It starts the preview, or selects the first item after the
/// heading.
void show_video_project(app::VideoProjectPage& page, const std::string& file, bool preview) {
    (void)page.open(dc::path_from_utf8(file));
    if (preview) {
        page.start_preview();
    } else if (!page.project().menus.empty()) {
        const auto& items = page.project().menus.front().pages.front().items;
        if (items.size() > 1) {
            page.view().select(items[1].id);
        }
    }
}

/// Opens the demo library: a database in memory, so the demo does not change the library of the user.
dc::Result<std::unique_ptr<dc::dub::RipCatalog>> demo_catalog() {
    auto catalog = app::memory_catalog();
    if (catalog.ok()) {
        catalog.value()->set_name("Demo library (in memory)");
    }
    return catalog;
}

/// Gives the opener of the shared DeckCast library, or an empty function when no profile is found.
app::CatalogOpener shared_opener() {
    if (!dc::db::find_profile().ok()) {
        return {};
    }
    return dc::dub::RipCatalog::open_shared;
}

/// Shows the sector map of an image: a floppy image on Create › Floppy, or a disc image on Convert › Disc image. It
/// uses the view, the layer and the angle of the options.
void show_sector_map(app::MainWindow& window, const Args& a, const std::function<void()>& wait) {
    const auto file = dc::path_from_utf8(a.sector_map);
    app::SectorMapPanel* panel = nullptr;
    if (dc::dub::is_floppy_image_file(file)) {
        window.show(app::PageId::create_floppy);
        window.floppy_page().open_image(file);
        panel = window.floppy_page().show_sector_map();
    } else {
        auto& page = window.convert_image_page();
        window.show(app::PageId::convert_disc_image);
        page.open_image(file);
        page.wait_for_worker();
        wait();
        page.start_sector_map();
        page.wait_for_worker();
        wait();
        panel = page.sector_map_panel();
    }
    if (panel != nullptr) {
        panel->show_view(static_cast<dc::usize>(std::max(a.sector_view, 0)));
        panel->show_layer(static_cast<dc::usize>(std::max(a.sector_layer, 0)));
        panel->show_choice(app::SectorMapView::Setting::angle, static_cast<dc::usize>(std::max(a.sector_angle, 0)));
        panel->select(panel->view(panel->shown()).item_count() / 2);
    }
}

/// Shows Explore › Partitions with the demo USB stick and a pending resize.
void show_demo_partitions(app::MainWindow& window, const std::function<void()>& wait) {
    window.show(app::PageId::explore_partitions);
    auto& page = window.partition_page();
    page.choose_drive("demo-usb-1");
    page.start_report();
    page.wait_for_worker();
    wait();
    (void)page.resize_partition(1, "48M");
    (void)page.add_partition("ntfs", "");
    page.select_partition(1);
}

/// Opens the file or the folder of the options on its page. Gives false when the options have none. With wait, the
/// function waits for the worker of the page and runs the posted results (the screenshot mode).
bool open_input(app::MainWindow& window, const Args& a, const std::function<void()>& wait) {
    /// Waits for the worker of a page in the screenshot mode.
    const auto settle = [&wait](auto& page) {
        if (wait) {
            page.wait_for_worker();
            wait();
        }
    };
    if (!a.sacd_image.empty()) {
        window.show(app::PageId::copy_sacd);
        window.sacd_page().open_image(dc::path_from_utf8(a.sacd_image));
        settle(window.sacd_page());
    } else if (!a.capture.empty()) {
        window.show(app::PageId::copy_capture);
        window.capture_page().open_capture(dc::path_from_utf8(a.capture));
        settle(window.capture_page());
        settle(window.capture_page());  // The first frame comes after the facts.
    } else if (!a.photo_cd_image.empty()) {
        window.show(app::PageId::copy_photo_cd);
        window.photo_cd_page().open_image(dc::path_from_utf8(a.photo_cd_image));
        settle(window.photo_cd_page());
    } else if (!a.photo_cd_pictures.empty()) {
        window.show(app::PageId::create_photo_cd);
        window.photo_cd_make_page().add_pictures({dc::path_from_utf8(a.photo_cd_pictures)});
        settle(window.photo_cd_make_page());
    } else if (!a.burn_cue.empty()) {
        window.show(app::PageId::burn_disc);
        if (wait) {
            window.burn_page().check_disc();  // The picture shows the disc of the demo burner.
            settle(window.burn_page());
        }
        window.burn_page().open_cue(dc::path_from_utf8(a.burn_cue));
        settle(window.burn_page());
    } else if (!a.dvd_project.empty()) {
        window.show(app::PageId::create_dvd_menus);
        show_video_project(window.dvd_page(), a.dvd_project, a.dvd_preview);
    } else if (!a.vcd_project.empty()) {
        window.show(app::PageId::create_video_cd);
        show_video_project(window.vcd_page(), a.vcd_project, a.vcd_preview);
    } else if (!a.cd_project.empty()) {
        window.show(app::PageId::create_audio_cd);
        window.cd_audio_page().open_path(dc::path_from_utf8(a.cd_project));
        settle(window.cd_audio_page());
    } else if (!a.explore_image.empty()) {
        window.show(app::PageId::explore_files);
        window.explore_files_page().open_image(dc::path_from_utf8(a.explore_image));
        settle(window.explore_files_page());
    } else if (!a.convert_image.empty()) {
        window.show(app::PageId::convert_disc_image);
        window.convert_image_page().open_image(dc::path_from_utf8(a.convert_image));
        settle(window.convert_image_page());
    } else if (!a.convert_audio.empty()) {
        window.show(app::PageId::convert_audio);
        window.convert_audio_page().add_files({dc::path_from_utf8(a.convert_audio)});
    } else if (!a.menu_items.empty()) {
        open_menu_items(window, a, wait);
    } else {
        return false;
    }
    return true;
}

/// Gives the arguments of the elevated restart: --no-elevate, so that a second prompt never comes, and the same
/// arguments (after --gather, the collected items with --checksums or --convert). --no-elevate is the first, because
/// --checksums and --convert take all the arguments after them as items.
std::vector<std::string> elevated_args(const Args& a, const std::vector<std::string>& raw) {
    std::vector<std::string> out{"--no-elevate"};
    if (a.gather) {
        out.push_back("--" + a.menu_action);
    }
    const auto& rest = a.gather ? a.menu_items : raw;
    out.insert(out.end(), rest.begin(), rest.end());
    return out;
}

/// Runs the posted functions when the caller asks. The screenshot mode uses it, because it has no event loop.
class PostQueue {
public:
    /// Adds a function. Any thread can call it.
    void post(std::function<void()> task) {
        const std::lock_guard lock{mutex_};
        tasks_.push_back(std::move(task));
    }

    /// Runs the functions until none is left. A function can post another one.
    void drain() {
        while (auto task = take()) {
            task();
        }
    }

private:
    /// Takes the oldest function, or gives an empty one.
    std::function<void()> take() {
        const std::lock_guard lock{mutex_};
        std::function<void()> task;
        if (!tasks_.empty()) {
            task = std::move(tasks_.front());
            tasks_.pop_front();
        }
        return task;
    }

    std::mutex mutex_;
    std::deque<std::function<void()>> tasks_;
};

/// Gives the fixed data of the program.
dc::app::ApplicationInfo program_info() {
    return {.program = "deckcast-dub",
            .title = std::string(dc::dub::program_name()),
            .product = ui::Product::dub,
            .size = {1280, 800},
            .min_size = {900, 560},
            .mode = ui::Mode::light,
            .about = dc::dub::about_info,
            .file_types = dc::dub::file_types};
}

/// The Dub program: one window with the pages.
class Program final : public dc::app::Application {
public:
    /// Makes the program. raw has all the arguments after the program name, for the elevated restart.
    explicit Program(std::vector<std::string> raw) : Application(program_info()), raw_(std::move(raw)) {}

    /// Keeps the settings of the frame in the folder with the settings of Dub.
    [[nodiscard]] std::filesystem::path settings_folder() const override { return app::settings_file().parent_path(); }

protected:
    /// Reads the options of Dub.
    bool on_option(const std::string& option, dc::app::Arguments& rest) override {
        return read_option(args_, option, rest);
    }

    /// Collects the items of the file manager, then asks Windows for administrator rights.
    std::optional<int> before_window() override {
        if (args_.gather) {
            if (const auto code = gather()) {
                return code;
            }
        }
        return elevate();
    }

    /// Makes the main window and opens the files of the options.
    dc::Result<void> start(ui::Window& window) override {
        const auto file = app::settings_file();
        auto& main_window = window_.emplace(
            window.root(), [this](std::function<void()> task) { post(std::move(task)); },
            args_.demo ? app::make_demo_source(150) : app::make_drive_source(), app::load_settings(file), file,
            args_.demo ? app::CatalogOpener(demo_catalog) : shared_opener(), true);
        attach(main_window);
        if (no_admin_) {
            main_window.show_no_admin(*no_admin_);
        }
        (void)open_input(main_window, args_, {});
        return {};
    }

    /// Opens the first file. The file manager starts one Dub for each file, because a page shows one project or image.
    void open_files(const std::vector<std::filesystem::path>& files) override { window_->open_file(files.front()); }

    /// Builds the window with the demo disc and the page of the options.
    dc::Result<void> start_screenshot(ui::Root& root) override {
        const auto drain = [this] { posts_.drain(); };
        app::AppSettings settings;
        settings.output_dir = "~/Music";
        auto& window = window_.emplace(
            root, [this](std::function<void()> task) { posts_.post(std::move(task)); }, app::make_demo_source(0),
            settings, std::filesystem::path{}, demo_catalog);
        window.wait_for_worker();
        drain();
        window.wait_for_cover();
        drain();
        window.show(args_.start_page ? app::PageId::start : app::PageId::copy_disc);
        if (args_.partitions) {
            show_demo_partitions(window, drain);
        } else if (!args_.sector_map.empty()) {
            show_sector_map(window, args_, drain);
        } else if (open_input(window, args_, drain)) {
            if (!args_.cd_project.empty()) {
                window.cd_audio_page().view().set_cursor(75 * 10);
            }
        } else if (args_.database_dialog) {
            window.show_database_dialog();
        } else {
            window.connect_database(demo_catalog);
            window.wait_for_database();
            drain();
            window.show_sample_progress();
        }
        window.pin_sub_tabs(true);  // The pictures of the docs show the sub-tabs.
        return {};
    }

    /// Stops the jobs and saves the settings.
    void stop() override { window_.reset(); }

private:
    /// Collects the items of the other processes that the file manager started. A value ends this process: another
    /// process shows the items, or there was an error.
    std::optional<int> gather() {
        if (dc::dub::find_menu_action(args_.menu_action) == nullptr) {
            return fail_start("unknown menu item " + args_.menu_action);
        }
        auto gathered = dc::dub::gather_items(dc::dub::default_gather_spool() / args_.menu_action, menu_items(args_));
        if (!gathered.ok()) {
            return fail_start(gathered.error().message);
        }
        if (!gathered.value()) {
            return 0;  // Another process shows these items.
        }
        args_.menu_items.clear();
        for (const auto& p : *gathered.value()) {
            args_.menu_items.push_back(dc::path_to_utf8(p));
        }
        return std::nullopt;
    }

    /// Windows: the drive tools need administrator rights, so asks for them with the UAC prompt at the start. A no goes
    /// on without them, with a notice. A value ends this process, because the elevated one started.
    std::optional<int> elevate() {
        if (args_.demo || args_.no_elevate || dc::process_is_elevated() ||
            !app::load_settings(app::settings_file()).ask_admin_at_start) {
            return std::nullopt;
        }
        const auto restarted = dc::restart_elevated(elevated_args(args_, raw_));
        if (restarted.ok() && restarted.value() == dc::ElevatedStart::started) {
            return 0;
        }
        if (restarted.ok() || restarted.error().code != dc::ErrorCode::unsupported) {
            no_admin_ = restarted.ok() ? std::string() : restarted.error().message;
        }
        return std::nullopt;
    }

    /// Writes an error and gives the exit code.
    [[nodiscard]] int fail_start(const std::string& message) const {
        std::fprintf(stderr, "%s: %s\n", info().program.c_str(), message.c_str());
        return 1;
    }

    std::vector<std::string> raw_;
    Args args_;
    std::optional<std::string> no_admin_;    ///< Dub has no administrator rights: the error, or empty for a no.
    PostQueue posts_;                        ///< The posted functions of the screenshot mode.
    std::optional<app::MainWindow> window_;  ///< The last member, because its threads use the others.
};

}  // namespace

/// Runs Dub and gives the exit code.
int main(int argc, char** argv) {
    return Program(std::vector<std::string>(argv + std::min(argc, 1), argv + argc)).run(argc, argv);
}
