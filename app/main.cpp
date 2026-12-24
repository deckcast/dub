// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

// deckcast-dub: the window program of DeckCast Dub.
//
// Options:
//   --demo              Use the demo disc in place of the CD drives.
//   --screenshot FILE   Draw the window with the demo disc during a rip into a PNG file, and stop.
//   --database-dialog   With --screenshot: draw the dialog "Connect to a database?" in place of the rip.
//   --start-page        With --screenshot: draw the start page in place of the rip.
//   --sacd-image FILE   Open an SACD image on the page Copy › SACD image.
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
//   --dark              Use the dark theme.
//   --version           Write the version, the repository, the licence and the components, and stop.

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <filesystem>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include <deckcast/base/path.hpp>
#include <deckcast/base/process.hpp>
#include <deckcast/db/profile.hpp>
#include <deckcast/dub/file_manager_menus.hpp>
#include <deckcast/dub/floppy_image.hpp>
#include <deckcast/dub/image_formats.hpp>
#include <deckcast/dub/version.hpp>
#include <deckcast/ui/image.hpp>
#include <deckcast/ui/surface.hpp>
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
    bool dark{false};
    bool version{false};
    std::string screenshot;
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
    std::vector<std::string> raw;         ///< All the arguments after the program name.
};

/// Reads the options. Unknown options are ignored, so that system options do not stop the program.
Args parse_args(int argc, char** argv) {
    Args a;
    for (int i = 1; i < argc; ++i) {
        a.raw.emplace_back(argv[i]);
    }
    for (int i = 1; i < argc; ++i) {
        if (std::strcmp(argv[i], "--no-elevate") == 0) {
            a.no_elevate = true;
        } else if (std::strcmp(argv[i], "--demo") == 0) {
            a.demo = true;
        } else if (std::strcmp(argv[i], "--dark") == 0) {
            a.dark = true;
        } else if (std::strcmp(argv[i], "--version") == 0) {
            a.version = true;
        } else if (std::strcmp(argv[i], "--partitions") == 0) {
            a.partitions = true;
        } else if (std::strcmp(argv[i], "--start-page") == 0) {
            a.start_page = true;
        } else if (std::strcmp(argv[i], "--database-dialog") == 0) {
            a.database_dialog = true;
        } else if (std::strcmp(argv[i], "--sacd-image") == 0 && i + 1 < argc) {
            a.sacd_image = argv[++i];
        } else if (std::strcmp(argv[i], "--photo-cd-image") == 0 && i + 1 < argc) {
            a.photo_cd_image = argv[++i];
        } else if (std::strcmp(argv[i], "--photo-cd-pictures") == 0 && i + 1 < argc) {
            a.photo_cd_pictures = argv[++i];
        } else if (std::strcmp(argv[i], "--burn-cue") == 0 && i + 1 < argc) {
            a.burn_cue = argv[++i];
        } else if (std::strcmp(argv[i], "--cd-project") == 0 && i + 1 < argc) {
            a.cd_project = argv[++i];
        } else if (std::strcmp(argv[i], "--dvd-project") == 0 && i + 1 < argc) {
            a.dvd_project = argv[++i];
        } else if (std::strcmp(argv[i], "--dvd-preview") == 0) {
            a.dvd_preview = true;
        } else if (std::strcmp(argv[i], "--vcd-project") == 0 && i + 1 < argc) {
            a.vcd_project = argv[++i];
        } else if (std::strcmp(argv[i], "--vcd-preview") == 0) {
            a.vcd_preview = true;
        } else if (std::strcmp(argv[i], "--convert-image") == 0 && i + 1 < argc) {
            a.convert_image = argv[++i];
        } else if (std::strcmp(argv[i], "--explore-image") == 0 && i + 1 < argc) {
            a.explore_image = argv[++i];
        } else if (std::strcmp(argv[i], "--sector-map") == 0 && i + 1 < argc) {
            a.sector_map = argv[++i];
        } else if (std::strcmp(argv[i], "--sector-view") == 0 && i + 1 < argc) {
            a.sector_view = std::atoi(argv[++i]);
        } else if (std::strcmp(argv[i], "--sector-layer") == 0 && i + 1 < argc) {
            a.sector_layer = std::atoi(argv[++i]);
        } else if (std::strcmp(argv[i], "--sector-angle") == 0 && i + 1 < argc) {
            a.sector_angle = std::atoi(argv[++i]);
        } else if (std::strcmp(argv[i], "--convert-audio") == 0 && i + 1 < argc) {
            a.convert_audio = argv[++i];
        } else if (std::strcmp(argv[i], "--checksums") == 0 || std::strcmp(argv[i], "--convert") == 0 ||
                   (std::strcmp(argv[i], "--gather") == 0 && i + 1 < argc)) {
            a.gather = std::strcmp(argv[i], "--gather") == 0;
            a.menu_action = a.gather ? std::string(argv[++i]) : std::string(argv[i] + 2);
            for (++i; i < argc; ++i) {
                a.menu_items.emplace_back(argv[i]);
            }
        } else if (std::strcmp(argv[i], "--screenshot") == 0 && i + 1 < argc) {
            a.screenshot = argv[++i];
        }
    }
    return a;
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
            window.show_page(app::PageId::convert_disc_image);
            window.convert_image_page().open_image(items.front());
            if (wait) {
                window.convert_image_page().wait_for_worker();
                wait();
            }
        } else {
            window.show_page(app::PageId::convert_audio);
            window.convert_audio_page().add_files(items);
        }
        return;
    }
    auto& page = window.checksum_page();
    window.show_page(app::PageId::explore_checksums);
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

/// Draws the window with the demo disc, without a window system, into a PNG file.
int screenshot(const Args& a) {
    ui::Root root(ui::Theme::make(ui::Product::dub, a.dark ? ui::Mode::dark : ui::Mode::light));
    std::mutex mutex;
    std::deque<std::function<void()>> posted;
    auto post = [&](std::function<void()> fn) {
        const std::lock_guard lock(mutex);
        posted.push_back(std::move(fn));
    };
    auto drain = [&] {
        for (;;) {
            std::function<void()> fn;
            {
                const std::lock_guard lock(mutex);
                if (posted.empty()) {
                    return;
                }
                fn = std::move(posted.front());
                posted.pop_front();
            }
            fn();
        }
    };
    app::AppSettings settings;
    settings.output_dir = "~/Music";
    app::MainWindow window(root, post, app::make_demo_source(0), settings, {}, demo_catalog);
    window.wait_for_worker();
    drain();
    window.wait_for_cover();
    drain();
    window.show_page(a.start_page ? app::PageId::start : app::PageId::copy_disc);
    if (!a.sacd_image.empty()) {
        window.show_page(app::PageId::copy_sacd);
        window.sacd_page().open_image(dc::path_from_utf8(a.sacd_image));
        window.sacd_page().wait_for_worker();
        drain();
    } else if (!a.photo_cd_image.empty()) {
        window.show_page(app::PageId::copy_photo_cd);
        window.photo_cd_page().open_image(dc::path_from_utf8(a.photo_cd_image));
        window.photo_cd_page().wait_for_worker();
        drain();
    } else if (!a.photo_cd_pictures.empty()) {
        window.show_page(app::PageId::create_photo_cd);
        window.photo_cd_make_page().add_pictures({dc::path_from_utf8(a.photo_cd_pictures)});
        window.photo_cd_make_page().wait_for_worker();
        drain();
    } else if (!a.burn_cue.empty()) {
        window.show_page(app::PageId::burn_disc);
        window.burn_page().check_disc();
        window.burn_page().wait_for_worker();
        drain();
        window.burn_page().open_cue(dc::path_from_utf8(a.burn_cue));
        window.burn_page().wait_for_worker();
        drain();
    } else if (!a.dvd_project.empty()) {
        window.show_page(app::PageId::create_dvd_menus);
        show_video_project(window.dvd_page(), a.dvd_project, a.dvd_preview);
    } else if (!a.vcd_project.empty()) {
        window.show_page(app::PageId::create_video_cd);
        show_video_project(window.vcd_page(), a.vcd_project, a.vcd_preview);
    } else if (!a.cd_project.empty()) {
        window.show_page(app::PageId::create_audio_cd);
        window.cd_audio_page().open_path(dc::path_from_utf8(a.cd_project));
        window.cd_audio_page().wait_for_worker();
        drain();
        window.cd_audio_page().view().set_cursor(75 * 10);
    } else if (!a.explore_image.empty()) {
        window.show_page(app::PageId::explore_files);
        window.explore_files_page().open_image(dc::path_from_utf8(a.explore_image));
        window.explore_files_page().wait_for_worker();
        drain();
    } else if (a.partitions) {
        window.show_page(app::PageId::explore_partitions);
        auto& page = window.partition_page();
        page.choose_drive("demo-usb-1");
        page.start_report();
        page.wait_for_worker();
        drain();
        (void)page.resize_partition(1, "48M");
        (void)page.add_partition("ntfs", "");
        page.select_partition(1);
    } else if (!a.sector_map.empty()) {
        const auto file = dc::path_from_utf8(a.sector_map);
        app::SectorMapPanel* panel = nullptr;
        if (dc::dub::is_floppy_image_file(file)) {
            window.show_page(app::PageId::create_floppy);
            window.floppy_page().open_image(file);
            panel = window.floppy_page().show_sector_map();
        } else {
            auto& page = window.convert_image_page();
            window.show_page(app::PageId::convert_disc_image);
            page.open_image(file);
            page.wait_for_worker();
            drain();
            page.start_sector_map();
            page.wait_for_worker();
            drain();
            panel = page.sector_map_panel();
        }
        if (panel != nullptr) {
            panel->show_view(static_cast<dc::usize>(std::max(a.sector_view, 0)));
            panel->show_layer(static_cast<dc::usize>(std::max(a.sector_layer, 0)));
            panel->show_choice(dc::dub::app::SectorMapView::Setting::angle,
                               static_cast<dc::usize>(std::max(a.sector_angle, 0)));
            panel->select(panel->view(panel->shown()).item_count() / 2);
        }
    } else if (!a.convert_image.empty()) {
        window.show_page(app::PageId::convert_disc_image);
        window.convert_image_page().open_image(dc::path_from_utf8(a.convert_image));
        window.convert_image_page().wait_for_worker();
        drain();
    } else if (!a.convert_audio.empty()) {
        window.show_page(app::PageId::convert_audio);
        window.convert_audio_page().add_files({dc::path_from_utf8(a.convert_audio)});
    } else if (!a.menu_items.empty()) {
        open_menu_items(window, a, drain);
    } else if (a.database_dialog) {
        window.show_database_dialog();
    } else {
        window.connect_database(demo_catalog);
        window.wait_for_database();
        drain();
        window.show_sample_progress();
    }
    window.shell().pin_sub_tabs(true);  // The pictures of the docs show the sub-tabs.
    const ui::Size size{1280, 800};
    root.layout(size);
    root.tick(0.0);
    root.layout(size);
    ui::SoftwareSurface surface(size, 2.0f);
    root.paint(surface.begin());
    surface.end();
    if (auto ok = ui::write_png(surface.to_image(), a.screenshot); !ok.ok()) {
        std::fprintf(stderr, "deckcast-dub: %s\n", ok.error().message.c_str());
        return 1;
    }
    return 0;
}

}  // namespace

/// Gives the arguments of the elevated restart: the same arguments (after --gather, the collected items with
/// --checksums or --convert), and --no-elevate, so that a second prompt never comes.
std::vector<std::string> elevated_args(const Args& a) {
    std::vector<std::string> out;
    if (a.gather) {
        out.push_back("--" + a.menu_action);
        out.insert(out.end(), a.menu_items.begin(), a.menu_items.end());
    } else {
        out = a.raw;
    }
    out.emplace_back("--no-elevate");
    return out;
}

/// Writes the version, draws a screenshot, or opens the main window and runs the event loop.
int main(int argc, char** argv) {
    Args a = parse_args(argc, argv);
    if (a.version) {
        std::printf("%s", dc::format_about(dc::dub::about_info()).c_str());
        return 0;
    }
    if (!a.screenshot.empty()) {
        return screenshot(a);
    }

    if (a.gather) {
        if (dc::dub::find_menu_action(a.menu_action) == nullptr) {
            std::fprintf(stderr, "deckcast-dub: unknown menu item %s\n", a.menu_action.c_str());
            return 1;
        }
        auto gathered = dc::dub::gather_items(dc::dub::default_gather_spool() / a.menu_action, menu_items(a));
        if (!gathered.ok()) {
            std::fprintf(stderr, "deckcast-dub: %s\n", gathered.error().message.c_str());
            return 1;
        }
        if (!gathered.value()) {
            return 0;  // Another process shows these items.
        }
        a.menu_items.clear();
        for (const auto& p : *gathered.value()) {
            a.menu_items.push_back(dc::path_to_utf8(p));
        }
    }

    // Windows: the drive tools need administrator rights, so ask for them with the UAC prompt at the start. A no
    // goes on without them, with a notice.
    std::optional<std::string> no_admin;
    if (!a.demo && !a.no_elevate && !dc::process_is_elevated() &&
        app::load_settings(app::settings_file()).ask_admin_at_start) {
        auto restarted = dc::restart_elevated(elevated_args(a));
        if (restarted.ok() && restarted.value() == dc::ElevatedStart::started) {
            return 0;
        }
        if (restarted.ok() || restarted.error().code != dc::ErrorCode::unsupported) {
            no_admin = restarted.ok() ? std::string() : restarted.error().message;
        }
    }

    auto created = ui::App::create();
    if (!created.ok()) {
        std::fprintf(stderr, "deckcast-dub: %s\n", created.error().message.c_str());
        return 1;
    }
    auto application = std::move(created).value();
    auto opened =
        application->open_window({std::string(dc::dub::program_name()), {1280, 800}, {900, 560}},
                                 ui::Theme::make(ui::Product::dub, a.dark ? ui::Mode::dark : ui::Mode::light));
    if (!opened.ok()) {
        std::fprintf(stderr, "deckcast-dub: %s\n", opened.error().message.c_str());
        return 1;
    }
    ui::Window& window = *opened.value();
    const auto file = app::settings_file();
    auto source = a.demo ? app::make_demo_source(150) : app::make_drive_source();
    app::MainWindow main_window(
        window.root(), [&application](std::function<void()> fn) { application->post(std::move(fn)); },
        std::move(source), app::load_settings(file), file, a.demo ? app::CatalogOpener(demo_catalog) : shared_opener(),
        true);
    main_window.set_about(dc::dub::about_info());
    main_window.set_quit([&application] { application->quit(); });
    if (no_admin) {
        main_window.show_no_admin(*no_admin);
    }
    if (!a.sacd_image.empty()) {
        main_window.show_page(app::PageId::copy_sacd);
        main_window.sacd_page().open_image(dc::path_from_utf8(a.sacd_image));
    } else if (!a.photo_cd_image.empty()) {
        main_window.show_page(app::PageId::copy_photo_cd);
        main_window.photo_cd_page().open_image(dc::path_from_utf8(a.photo_cd_image));
    } else if (!a.photo_cd_pictures.empty()) {
        main_window.show_page(app::PageId::create_photo_cd);
        main_window.photo_cd_make_page().add_pictures({dc::path_from_utf8(a.photo_cd_pictures)});
    } else if (!a.burn_cue.empty()) {
        main_window.show_page(app::PageId::burn_disc);
        main_window.burn_page().open_cue(dc::path_from_utf8(a.burn_cue));
    } else if (!a.dvd_project.empty()) {
        main_window.show_page(app::PageId::create_dvd_menus);
        (void)main_window.dvd_page().open(dc::path_from_utf8(a.dvd_project));
    } else if (!a.vcd_project.empty()) {
        main_window.show_page(app::PageId::create_video_cd);
        (void)main_window.vcd_page().open(dc::path_from_utf8(a.vcd_project));
    } else if (!a.cd_project.empty()) {
        main_window.show_page(app::PageId::create_audio_cd);
        main_window.cd_audio_page().open_path(dc::path_from_utf8(a.cd_project));
    } else if (!a.explore_image.empty()) {
        main_window.show_page(app::PageId::explore_files);
        main_window.explore_files_page().open_image(dc::path_from_utf8(a.explore_image));
    } else if (!a.convert_image.empty()) {
        main_window.show_page(app::PageId::convert_disc_image);
        main_window.convert_image_page().open_image(dc::path_from_utf8(a.convert_image));
    } else if (!a.convert_audio.empty()) {
        main_window.show_page(app::PageId::convert_audio);
        main_window.convert_audio_page().add_files({dc::path_from_utf8(a.convert_audio)});
    } else if (!a.menu_items.empty()) {
        open_menu_items(main_window, a, {});
    }
    return application->run();
}
