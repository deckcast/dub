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
//   --convert-image F   Open a disc image on the page Convert › Disc image.
//   --convert-audio P   Add an audio file or the audio files of a folder on the page Convert › Audio files.
//   --checksums P...    Add files and folders on the page Explore › Checksums: all the arguments after it. When
//                       all are checksum files, the page checks them at once. The file manager menus use it.
//   --dark              Use the dark theme.
//   --version           Write the version, the repository, the licence and the components, and stop.

#include <cstdio>
#include <cstring>
#include <deque>
#include <filesystem>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

#include <deckcast/base/path.hpp>
#include <deckcast/db/profile.hpp>
#include <deckcast/dub/version.hpp>
#include <deckcast/ui/image.hpp>
#include <deckcast/ui/surface.hpp>
#include <deckcast/ui/ui.hpp>
#include <deckcast/ui/window.hpp>

#include "about_info.hpp"
#include "app_settings.hpp"
#include "disc_source.hpp"
#include "main_window.hpp"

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
    std::string convert_audio;
    std::string photo_cd_image;
    std::string photo_cd_pictures;
    std::string burn_cue;
    std::vector<std::string> checksums;  ///< The items of --checksums.
};

/// Reads the options. Unknown options are ignored, so that system options do not stop the program.
Args parse_args(int argc, char** argv) {
    Args a;
    for (int i = 1; i < argc; ++i) {
        if (std::strcmp(argv[i], "--demo") == 0) {
            a.demo = true;
        } else if (std::strcmp(argv[i], "--dark") == 0) {
            a.dark = true;
        } else if (std::strcmp(argv[i], "--version") == 0) {
            a.version = true;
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
        } else if (std::strcmp(argv[i], "--convert-image") == 0 && i + 1 < argc) {
            a.convert_image = argv[++i];
        } else if (std::strcmp(argv[i], "--convert-audio") == 0 && i + 1 < argc) {
            a.convert_audio = argv[++i];
        } else if (std::strcmp(argv[i], "--checksums") == 0) {
            for (++i; i < argc; ++i) {
                a.checksums.emplace_back(argv[i]);
            }
        } else if (std::strcmp(argv[i], "--screenshot") == 0 && i + 1 < argc) {
            a.screenshot = argv[++i];
        }
    }
    return a;
}

/// Gives the paths of the --checksums items.
std::vector<std::filesystem::path> checksum_items(const Args& a) {
    std::vector<std::filesystem::path> items;
    for (const auto& c : a.checksums) {
        items.push_back(dc::path_from_utf8(c));
    }
    return items;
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
    window.show_page(a.start_page ? app::Page::start : app::Page::copy_disc);
    if (!a.sacd_image.empty()) {
        window.show_page(app::Page::copy_sacd);
        window.sacd_page().open_image(dc::path_from_utf8(a.sacd_image));
        window.sacd_page().wait_for_worker();
        drain();
    } else if (!a.photo_cd_image.empty()) {
        window.show_page(app::Page::copy_photo_cd);
        window.photo_cd_page().open_image(dc::path_from_utf8(a.photo_cd_image));
        window.photo_cd_page().wait_for_worker();
        drain();
    } else if (!a.photo_cd_pictures.empty()) {
        window.show_page(app::Page::create_photo_cd);
        window.photo_cd_make_page().add_pictures({dc::path_from_utf8(a.photo_cd_pictures)});
        window.photo_cd_make_page().wait_for_worker();
        drain();
    } else if (!a.burn_cue.empty()) {
        window.show_page(app::Page::burn_disc);
        window.burn_page().check_disc();
        window.burn_page().wait_for_worker();
        drain();
        window.burn_page().open_cue(dc::path_from_utf8(a.burn_cue));
        window.burn_page().wait_for_worker();
        drain();
    } else if (!a.convert_image.empty()) {
        window.show_page(app::Page::convert_disc_image);
        window.convert_image_page().open_image(dc::path_from_utf8(a.convert_image));
        window.convert_image_page().wait_for_worker();
        drain();
    } else if (!a.convert_audio.empty()) {
        window.show_page(app::Page::convert_audio);
        window.convert_audio_page().add_files({dc::path_from_utf8(a.convert_audio)});
    } else if (!a.checksums.empty()) {
        window.show_page(app::Page::explore_checksums);
        window.checksum_page().add_items(checksum_items(a));
        window.checksum_page().wait_for_worker();
        drain();
        window.checksum_page().start();
        window.checksum_page().wait_for_worker();
        drain();
    } else if (a.database_dialog) {
        window.show_database_dialog();
    } else {
        window.connect_database(demo_catalog);
        window.wait_for_database();
        drain();
        window.show_sample_progress();
    }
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

/// Writes the version, draws a screenshot, or opens the main window and runs the event loop.
int main(int argc, char** argv) {
    const Args a = parse_args(argc, argv);
    if (a.version) {
        std::printf("%s", dc::format_about(dc::dub::about_info()).c_str());
        return 0;
    }
    if (!a.screenshot.empty()) {
        return screenshot(a);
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
    if (!a.sacd_image.empty()) {
        main_window.show_page(app::Page::copy_sacd);
        main_window.sacd_page().open_image(dc::path_from_utf8(a.sacd_image));
    } else if (!a.photo_cd_image.empty()) {
        main_window.show_page(app::Page::copy_photo_cd);
        main_window.photo_cd_page().open_image(dc::path_from_utf8(a.photo_cd_image));
    } else if (!a.photo_cd_pictures.empty()) {
        main_window.show_page(app::Page::create_photo_cd);
        main_window.photo_cd_make_page().add_pictures({dc::path_from_utf8(a.photo_cd_pictures)});
    } else if (!a.burn_cue.empty()) {
        main_window.show_page(app::Page::burn_disc);
        main_window.burn_page().open_cue(dc::path_from_utf8(a.burn_cue));
    } else if (!a.convert_image.empty()) {
        main_window.show_page(app::Page::convert_disc_image);
        main_window.convert_image_page().open_image(dc::path_from_utf8(a.convert_image));
    } else if (!a.convert_audio.empty()) {
        main_window.show_page(app::Page::convert_audio);
        main_window.convert_audio_page().add_files({dc::path_from_utf8(a.convert_audio)});
    } else if (!a.checksums.empty()) {
        main_window.show_page(app::Page::explore_checksums);
        auto& page = main_window.checksum_page();
        page.add_items(checksum_items(a));
        if (page.mode() == app::ChecksumPage::Mode::check) {
            page.start();
        }
    }
    return application->run();
}
