// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/base/types.hpp>

#include <gtest/gtest.h>
#include <zlib.h>

#include <deque>
#include <filesystem>
#include <fstream>
#include <functional>
#include <mutex>
#include <string>
#include <vector>

#include "app_settings.hpp"
#include "photo_cd_page.hpp"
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

/// Writes the Photo CD disc image of the core vectors (BIN and CUE) into a folder, and gives the CUE sheet.
std::filesystem::path disc_image(const std::filesystem::path& dir) {
    const std::filesystem::path vectors(DUB_PCD_VECTORS);
    gzFile in = gzopen((vectors / "DISC.BIN.gz").string().c_str(), "rb");
    EXPECT_NE(in, nullptr);
    std::ofstream out(dir / "DISC.BIN", std::ios::binary);
    std::vector<char> part(1U << 16U);
    for (int got = gzread(in, part.data(), 1U << 16U); got > 0; got = gzread(in, part.data(), 1U << 16U)) {
        out.write(part.data(), got);
    }
    gzclose(in);
    std::filesystem::copy_file(vectors / "DISC.CUE", dir / "DISC.CUE");
    return dir / "DISC.CUE";
}

/// The window parts that the page needs.
struct Fixture {
    test::TestDir dir;
    ui::Root root{ui::Theme::make(ui::Product::dub, ui::Mode::light)};
    Shell shell{root, {}, true};
    PostQueue posts;
    AppSettings settings;

    /// Opens an image in the page and waits for the read.
    void open(PhotoCdPage& page, const std::filesystem::path& image) {
        page.open_image(image);
        page.wait_for_worker();
        posts.drain();
    }

    /// Runs the copy and waits for it.
    void copy(PhotoCdPage& page) {
        page.start_copy();
        page.wait_for_worker();
        posts.drain();
    }
};

/// The page reads a disc, shows its pictures and a thumbnail, and copies them to TIFF at 4Base.
TEST(PhotoCdPage, ReadsAndCopiesADisc) {
    Fixture f;
    f.settings.output_dir = f.dir.path() / "out";
    PhotoCdPage page(f.root, f.shell, f.posts.poster(), f.settings);
    EXPECT_EQ(page.state(), PhotoCdPage::State::empty);
    EXPECT_FALSE(page.can_copy());

    f.open(page, disc_image(f.dir.path()));
    ASSERT_EQ(page.state(), PhotoCdPage::State::ready) << page.notice_text();
    ASSERT_TRUE(page.disc().has_value());
    const auto& model = page.picture_model();
    ASSERT_EQ(model.row_count(), 2U);
    EXPECT_EQ(model.cell(0, 1), "IMG0001.PCD");
    EXPECT_EQ(model.cell(0, 2), "Base (768 x 512)");
    EXPECT_EQ(model.cell(0, 3), "90° left");
    EXPECT_EQ(model.cell(1, 2), "16Base (3072 x 2048)");
    EXPECT_EQ(model.cell(1, 3), "None");

    // The first picture is upright in the preview: 128 wide and 192 high.
    ASSERT_NE(page.preview_image(), nullptr);
    EXPECT_EQ(page.preview_image()->width, 128);
    EXPECT_EQ(page.preview_image()->height, 192);
    page.preview(1);
    ASSERT_NE(page.preview_image(), nullptr);
    EXPECT_EQ(page.preview_image()->width, 192);

    page.choose_format(PictureFormat::tiff);
    page.choose_level(fs::PcdLevel::four_base);
    EXPECT_EQ(f.settings.photo_cd_format, 1);
    EXPECT_EQ(f.settings.photo_cd_level, 3);
    ASSERT_TRUE(page.can_copy());
    f.copy(page);
    EXPECT_EQ(page.state(), PhotoCdPage::State::ready);
    ASSERT_TRUE(page.last_report().has_value()) << page.notice_text();
    ASSERT_EQ(page.last_report()->pictures.size(), 2U);
    EXPECT_EQ(page.last_report()->pictures[0].output.extension(), ".tiff");
    EXPECT_TRUE(std::filesystem::exists(page.last_report()->pictures[1].output));
    EXPECT_EQ(model.cell(0, 5), "Copied, 512 x 768");
    EXPECT_EQ(model.cell(1, 5), "Copied, 1536 x 1024");
    EXPECT_NE(page.notice_text().find("2 pictures copied to TIFF"), std::string::npos) << page.notice_text();

    // A second copy without "Replace files" finds the files and fails.
    f.copy(page);
    EXPECT_FALSE(page.last_report().has_value());
    EXPECT_NE(page.notice_text().find("The copy failed"), std::string::npos) << page.notice_text();
}

/// A file that is not a Photo CD gives a notice and no pictures.
TEST(PhotoCdPage, RefusesAFileThatIsNotAPhotoCd) {
    Fixture f;
    PhotoCdPage page(f.root, f.shell, f.posts.poster(), f.settings);
    const auto bad = f.dir.path() / "bad.iso";
    std::ofstream(bad, std::ios::binary) << std::string(40 * 2048, '\0');
    f.open(page, bad);
    EXPECT_EQ(page.state(), PhotoCdPage::State::empty);
    EXPECT_FALSE(page.disc().has_value());
    EXPECT_NE(page.notice_text().find("not a Photo CD image"), std::string::npos) << page.notice_text();
}

/// The size text and the image conversion.
TEST(PhotoCdPage, DescribesLevelsAndConvertsPictures) {
    EXPECT_EQ(describe_pcd_level(fs::PcdLevel::base16), "Base/16 (192 x 128)");
    fs::PcdRgb rgb{2, 1, {1, 2, 3, 4, 5, 6}};
    const auto image = to_ui_image(rgb);
    ASSERT_EQ(image.pixels.size(), 2U);
    EXPECT_EQ(image.at(1, 0).r, 4U);
    EXPECT_EQ(image.at(1, 0).a, 255U);
}

}  // namespace
}  // namespace dc::dub::app
