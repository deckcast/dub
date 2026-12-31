// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/dub/cd_project.hpp>
#include <deckcast/dub/dsd_project.hpp>
#include <deckcast/dub/dvd_project.hpp>
#include <deckcast/dub/file_types.hpp>
#include <deckcast/dub/floppy_image.hpp>
#include <deckcast/dub/image_formats.hpp>
#include <deckcast/dub/vcd_project.hpp>

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <filesystem>
#include <string>
#include <string_view>
#include <system_error>

#include "main_window.hpp"
#include "post_queue.hpp"

namespace dc::dub::app {
namespace {

/// Gives the type of a file with an extension, or nullptr. The types must live longer than the result.
const FileType* find(const FileTypeSet& set, std::string_view extension) {
    return set.find("file" + std::string(extension));
}

/// Checks that Dub owns its four project types.
TEST(FileTypes, OwnsTheProjects) {
    const FileTypeSet set = file_types();
    EXPECT_EQ(set.program, "deckcast-dub");
    for (const std::string_view e : {std::string_view(kCdProjectExtension), std::string_view(kDvdProjectExtension),
                                     std::string_view(kVcdProjectExtension), std::string_view(kDsdProjectExtension)}) {
        const auto* type = find(set, e);
        ASSERT_NE(type, nullptr) << e;
        EXPECT_EQ(type->role, FileTypeRole::owner) << e;
    }
    EXPECT_EQ(std::count_if(set.types.begin(), set.types.end(),
                            [](const FileType& t) { return t.role == FileTypeRole::owner; }),
              4);
}

/// Checks that each disc image that Dub opens is in the list, except the archives. A new format in
/// disc_image_extensions() must also go into app/file_types.json.
TEST(FileTypes, HasEachDiscImage) {
    const FileTypeSet set = file_types();
    constexpr std::array<std::string_view, 3> kArchives{".gz", ".bz2", ".zip"};
    for (const std::string_view e : disc_image_extensions()) {
        const bool archive = std::find(kArchives.begin(), kArchives.end(), e) != kArchives.end();
        EXPECT_EQ(find(set, e) == nullptr, archive) << e;
    }
}

/// Checks that Dub can open each type of the list, and that the page is correct.
TEST(FileTypes, HasAPageForEachType) {
    for (const auto& type : file_types().types) {
        for (const auto& e : type.extensions) {
            const std::filesystem::path file = "a" + e;
            const PageId page = page_of_file(file);
            if (type.role == FileTypeRole::owner) {
                EXPECT_NE(page, PageId::explore_files) << e;
            } else if (page == PageId::explore_files) {
                EXPECT_TRUE(is_disc_image_file(file) || type.id == "forensic-image" || type.id == "udf-image") << e;
            } else if (page == PageId::copy_capture) {
                EXPECT_TRUE(type.id == "video-capture" || type.id == "raw-capture") << e;
            } else {
                EXPECT_EQ(page, PageId::create_floppy) << e;
                EXPECT_TRUE(is_floppy_image_file(file)) << e;
            }
        }
    }
    EXPECT_EQ(page_of_file("A.DUBCD"), PageId::create_audio_cd);
    EXPECT_EQ(page_of_file("a.dubdvd"), PageId::create_dvd_menus);
    EXPECT_EQ(page_of_file("a.dubvcd"), PageId::create_video_cd);
    EXPECT_EQ(page_of_file("a.dubsacd"), PageId::create_sacd);
    EXPECT_EQ(page_of_file("disc.tbc"), PageId::copy_capture);
    EXPECT_EQ(page_of_file("disc.tbc.json"), PageId::copy_capture);
    EXPECT_EQ(page_of_file("disc.LDF"), PageId::copy_capture);
    EXPECT_NE(page_of_file("music.flac"), PageId::copy_capture);
    EXPECT_EQ(page_of_file("a.img"), PageId::explore_files);
}

/// Checks that a file opens on its page, and that a page with unsaved work asks first.
TEST(FileTypes, OpensAFileOnItsPage) {
    const auto dir = std::filesystem::temp_directory_path() / "dub_test_open_file";
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
    std::filesystem::create_directories(dir);
    ui::Root root(ui::Theme::make(ui::Product::dub, ui::Mode::light));
    test::PostQueue posts;
    AppSettings settings;
    settings.online = false;
    MainWindow window(root, posts.poster(), make_demo_source(0), settings, {});
    root.layout({1280, 800});
    window.wait_for_worker();
    posts.drain();

    const auto file = dir / "disc.dubdvd";
    ASSERT_TRUE(window.dvd_page().save(file).ok());
    window.show(PageId::start);
    window.open_file(file);
    EXPECT_EQ(window.current(), PageId::create_dvd_menus);
    EXPECT_FALSE(window.dvd_page().dirty());
    EXPECT_EQ(root.popup_count(), 0U);

    window.dvd_page().add_text();
    ASSERT_TRUE(window.dvd_page().dirty());
    window.open_file(file);
    EXPECT_EQ(root.popup_count(), 1U);
    EXPECT_TRUE(window.dvd_page().dirty());  // Nothing opens before the answer.
    std::filesystem::remove_all(dir, ec);
}

}  // namespace
}  // namespace dc::dub::app
