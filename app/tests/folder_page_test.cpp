// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/base/types.hpp>
#include <deckcast/dub/folder_scan.hpp>

#include <gtest/gtest.h>

#include <deque>
#include <filesystem>
#include <fstream>
#include <functional>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

#include "app_settings.hpp"
#include "data_disc_page.hpp"
#include "folder_page.hpp"
#include "shell.hpp"
#include "test_dir.hpp"

namespace dc::dub::app {
namespace {

/// A queue of posted functions that the test runs on its own thread, as the event loop does.
class PostQueue {
public:
    /// Gives the post function of the queue.
    FolderPage::Poster poster() {
        return [this](std::function<void()> fn) {
            const std::lock_guard lock(mutex_);
            queue_.push_back(std::move(fn));
        };
    }

    /// Runs the posted functions until the queue is empty, and tells if it ran one.
    bool drain() {
        bool ran = false;
        for (;;) {
            std::function<void()> fn;
            {
                const std::lock_guard lock(mutex_);
                if (queue_.empty()) {
                    return ran;
                }
                fn = std::move(queue_.front());
                queue_.pop_front();
            }
            fn();
            ran = true;
        }
    }

private:
    std::mutex mutex_;
    std::deque<std::function<void()>> queue_;
};

/// Writes a file of a number of bytes.
void put(const std::filesystem::path& file, usize bytes) {
    std::filesystem::create_directories(file.parent_path());
    std::ofstream(file, std::ios::binary) << std::string(bytes, 'd');
}

/// The window parts that the pages need.
struct Fixture {
    test::TestDir dir;
    ui::Root root{ui::Theme::make(ui::Product::dub, ui::Mode::light)};
    Shell shell{root, {}, true};
    PostQueue posts;
    AppSettings settings;

    /// Makes the output folder.
    Fixture() {
        settings.output_dir = dir.path() / "out";
        std::filesystem::create_directories(settings.output_dir);
    }

    /// Runs the workers and the posted functions until no function is left. A job can start the next job.
    template <class... Page>
    void settle(Page&... pages) {
        for (int i = 0; i < 10; ++i) {
            (pages.wait_for_worker(), ...);
            if (!posts.drain()) {
                return;
            }
        }
    }
};

/// Examines a data folder, shows its facts and tasks, and gives a task to the action.
TEST(FolderPage, ExaminesAndOffers) {
    Fixture f;
    put(f.dir.path() / "Backup" / "a" / "report.docx", 1000);
    put(f.dir.path() / "Backup" / "notes.txt", 500);
    FolderPage page(f.root, f.shell, f.posts.poster(), f.settings);
    EXPECT_FALSE(page.offers(FolderOffer::image));
    std::optional<FolderOffer> chosen;
    page.set_action([&chosen](const FolderScan&, FolderOffer offer) { chosen = offer; });
    page.set_folder(f.dir.path() / "Backup");
    EXPECT_TRUE(page.busy());
    f.settle(page);
    EXPECT_FALSE(page.busy());
    ASSERT_TRUE(page.scan().has_value());
    EXPECT_EQ(page.scan()->kind, FolderKind::data);
    EXPECT_EQ(page.fact_model().cell(1, 1), "Data");
    EXPECT_TRUE(page.offers(FolderOffer::image));
    EXPECT_TRUE(page.offers(FolderOffer::usb));
    EXPECT_FALSE(page.offers(FolderOffer::open_cue));
    page.run_offer(FolderOffer::open_cue);
    EXPECT_FALSE(chosen.has_value());
    page.run_offer(FolderOffer::image);
    EXPECT_EQ(chosen, FolderOffer::image);

    page.set_folder(f.dir.path() / "missing");
    f.settle(page);
    EXPECT_NE(page.notice_text().find("could not be examined"), std::string::npos) << page.notice_text();
    EXPECT_FALSE(page.offers(FolderOffer::image));
}

/// Opens a folder on Create › Data disc with the file systems of its kind, builds the image and gives it to the
/// USB action.
TEST(FolderPage, OpensAsDataDiscAndBuilds) {
    Fixture f;
    const auto bd = f.dir.path() / "Holiday Film";
    put(bd / "BDMV" / "index.bdmv", 3000);
    put(bd / "CERTIFICATE" / "id.bdmv", 100);
    auto scan = scan_folder(bd);
    ASSERT_TRUE(scan.ok());
    ASSERT_EQ(scan.value().kind, FolderKind::bluray);

    DataDiscPage data(f.root, f.shell, f.posts.poster(), f.settings);
    std::optional<std::filesystem::path> to_usb;
    data.set_usb_action([&to_usb](const std::filesystem::path& image) { to_usb = image; });
    data.open_folder(folder_build_settings(scan.value()), DataDiscPage::AfterOpen::usb);
    f.settle(data);
    ASSERT_EQ(data.items().size(), 1U);
    EXPECT_EQ(f.settings.data_systems, 4);  // UDF alone.
    EXPECT_EQ(f.settings.data_udf, 4);      // UDF 2.50.
    ASSERT_TRUE(data.last_report().has_value()) << data.notice_text();
    EXPECT_EQ(data.last_report()->label, "HOLIDAY_FILM");
    ASSERT_TRUE(to_usb.has_value());
    EXPECT_TRUE(std::filesystem::exists(*to_usb));

    // Open only: no build.
    to_usb.reset();
    data.open_folder(folder_build_settings(scan.value()), DataDiscPage::AfterOpen::nothing);
    f.settle(data);
    EXPECT_FALSE(data.last_report().has_value());
    EXPECT_FALSE(to_usb.has_value());
}

}  // namespace
}  // namespace dc::dub::app
