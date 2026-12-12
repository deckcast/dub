// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/base/types.hpp>
#include <deckcast/dub/photo_cd_copy.hpp>

#include <gtest/gtest.h>

#include <deque>
#include <filesystem>
#include <fstream>
#include <functional>
#include <mutex>
#include <string>
#include <vector>

#include "app_settings.hpp"
#include "photo_cd_make_page.hpp"
#include "shell.hpp"
#include "test_dir.hpp"

namespace dc::dub::app {
namespace {

/// A queue of posted functions that the test runs on its own thread, as the event loop does.
class PostQueue {
public:
    /// Gives the post function of the queue.
    Poster poster() {
        return [this](std::function<void()> fn) {
            const std::lock_guard lock(mutex_);
            queue_.push_back(std::move(fn));
        };
    }

    /// Runs the posted functions until the queue is empty.
    void drain() {
        for (;;) {
            std::function<void()> fn;
            {
                const std::lock_guard lock(mutex_);
                if (queue_.empty()) {
                    return;
                }
                fn = std::move(queue_.front());
                queue_.pop_front();
            }
            fn();
        }
    }

private:
    std::mutex mutex_;
    std::deque<std::function<void()>> queue_;
};

/// Writes a PNG test picture of a size into a file.
void write_picture(const std::filesystem::path& file, u32 width, u32 height) {
    fs::PcdRgb p{width, height, {}};
    p.rgb.resize(usize{width} * height * 3);
    for (usize i = 0; i < p.rgb.size(); ++i) {
        p.rgb[i] = static_cast<u8>((i * 7) / 5);
    }
    const auto png = encode_png(p);
    ASSERT_TRUE(png.ok());
    std::ofstream(file, std::ios::binary)
        .write(reinterpret_cast<const char*>(png.value().data()), static_cast<std::streamsize>(png.value().size()));
}

/// The window parts that the page needs.
struct Fixture {
    test::TestDir dir;
    ui::Root root{ui::Theme::make(ui::Product::dub, ui::Mode::light)};
    Shell shell{root, {}, true};
    PostQueue posts;
    AppSettings settings;

    /// Adds pictures and waits for the read.
    void add(PhotoCdMakePage& page, const std::vector<std::filesystem::path>& paths) {
        page.add_pictures(paths);
        page.wait_for_worker();
        posts.drain();
    }

    /// Runs the make and waits for it.
    void make(PhotoCdMakePage& page) {
        page.start_make();
        page.wait_for_worker();
        posts.drain();
    }
};

/// The page reads a folder of pictures, shows a preview, and makes a disc image that reads back.
TEST(PhotoCdMakePage, MakesADiscFromAFolder) {
    Fixture f;
    f.settings.output_dir = f.dir.path() / "out";
    std::filesystem::create_directories(f.settings.output_dir);
    const auto pictures = f.dir.path() / "pictures";
    std::filesystem::create_directories(pictures);
    write_picture(pictures / "b.png", 300, 200);
    write_picture(pictures / "a.png", 200, 400);
    std::ofstream(pictures / "notes.txt") << "x";

    PhotoCdMakePage page(f.root, f.shell, f.posts.poster(), f.settings);
    EXPECT_FALSE(page.can_make());
    f.add(page, {pictures});
    ASSERT_EQ(page.sources().size(), 2U) << page.notice_text();
    const auto& model = page.picture_model();
    EXPECT_EQ(model.cell(0, 1), "a.png");
    EXPECT_EQ(model.cell(0, 2), "200 x 400");
    EXPECT_EQ(model.cell(1, 1), "b.png");
    EXPECT_EQ(model.cell(1, 3), "pictures");
    ASSERT_NE(page.preview_image(), nullptr);
    EXPECT_EQ(page.preview_image()->width, 120);
    EXPECT_EQ(page.preview_image()->height, 240);

    // The same folder again adds nothing.
    f.add(page, {pictures});
    EXPECT_EQ(page.sources().size(), 2U);
    EXPECT_NE(page.notice_text().find("No new pictures"), std::string::npos) << page.notice_text();

    f.settings.photo_cd_make_level = 0;
    ASSERT_TRUE(page.can_make());
    f.make(page);
    ASSERT_TRUE(page.last_report().has_value()) << page.notice_text();
    EXPECT_EQ(page.last_report()->pictures, 2);
    EXPECT_TRUE(page.last_report()->cdi_viewer);
    EXPECT_EQ(model.cell(0, 4), "On the disc");
    EXPECT_TRUE(std::filesystem::exists(f.settings.output_dir / "PHOTO_CD.CUE"));
    auto image = PhotoCdImage::open(f.settings.output_dir / "PHOTO_CD.CUE");
    ASSERT_TRUE(image.ok()) << image.error().message;
    EXPECT_EQ(image.value()->disc().pictures.size(), 2U);
    EXPECT_EQ(image.value()->disc().pictures[0].info.rotation, 1);

    // A second make without "Replace files" finds the files and fails.
    f.make(page);
    EXPECT_FALSE(page.last_report().has_value());
    EXPECT_NE(page.notice_text().find("could not be made"), std::string::npos) << page.notice_text();

    page.preview(1);
    page.remove_selected();
    EXPECT_EQ(page.sources().size(), 1U);
    page.clear();
    EXPECT_TRUE(page.sources().empty());
    EXPECT_FALSE(page.can_make());
}

/// A file that is not a picture shows its error and blocks the make.
TEST(PhotoCdMakePage, BlocksABadPicture) {
    Fixture f;
    PhotoCdMakePage page(f.root, f.shell, f.posts.poster(), f.settings);
    const auto bad = f.dir.path() / "bad.jpg";
    std::ofstream(bad) << "not a picture";
    f.add(page, {bad});
    ASSERT_EQ(page.sources().size(), 1U);
    EXPECT_FALSE(page.sources()[0].error.empty());
    EXPECT_EQ(page.picture_model().cell(0, 4), "Cannot read");
    EXPECT_FALSE(page.can_make());
    EXPECT_NE(page.notice_text().find("could not be read"), std::string::npos) << page.notice_text();
}

/// An Image Pac gives its size and an upright preview.
TEST(PhotoCdMakePage, ReadsAnImagePac) {
    test::TestDir dir;
    write_picture(dir.path() / "p.png", 200, 300);
    PhotoCdMakeSettings settings;
    settings.pictures = {dir.path() / "p.png"};
    settings.output = dir.path() / "D.BIN";
    settings.level = fs::PcdLevel::base;
    auto made = make_photo_cd(settings);
    ASSERT_TRUE(made.ok());
    auto image = PhotoCdImage::open(made.value().cue);
    ASSERT_TRUE(image.ok());
    auto pac = image.value()->read_pac(1);
    ASSERT_TRUE(pac.ok());
    const auto pac_file = dir.path() / "IMG0001.PCD";
    std::ofstream(pac_file, std::ios::binary)
        .write(reinterpret_cast<const char*>(pac.value().data()), static_cast<std::streamsize>(pac.value().size()));
    const auto source = read_make_source(pac_file);
    EXPECT_TRUE(source.error.empty()) << source.error;
    EXPECT_EQ(source.width, 512U);
    EXPECT_EQ(source.height, 768U);
    ASSERT_NE(source.thumb, nullptr);
    EXPECT_EQ(source.thumb->width, 128);
    EXPECT_EQ(source.thumb->height, 192);
}

/// The CD-i choice of the page sets the viewer and the hold time of the make.
TEST(PhotoCdMakePage, CdiChoice) {
    PhotoCdMakeSettings settings;
    apply_cdi_choice(0, settings);
    EXPECT_FALSE(settings.cdi_viewer);
    apply_cdi_choice(1, settings);
    EXPECT_TRUE(settings.cdi_viewer);
    EXPECT_EQ(settings.cdi_hold_seconds, 0);
    apply_cdi_choice(4, settings);
    EXPECT_EQ(settings.cdi_hold_seconds, 15);
    apply_cdi_choice(9, settings);
    EXPECT_TRUE(settings.cdi_viewer);
    EXPECT_EQ(settings.cdi_hold_seconds, 8);
}

}  // namespace
}  // namespace dc::dub::app
