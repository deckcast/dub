// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/base/types.hpp>

#include <gtest/gtest.h>

#include <deque>
#include <filesystem>
#include <fstream>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include <deckcast/dub/data_build.hpp>

#include "app_settings.hpp"
#include "disc_source.hpp"
#include "shell.hpp"
#include "test_dir.hpp"
#include "usb_page.hpp"

namespace dc::dub::app {
namespace {

/// A queue of posted functions that the test runs on its own thread, as the event loop does.
class PostQueue {
public:
    /// Gives the post function of the queue.
    UsbPage::Poster poster() {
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

/// The window parts that the page needs, with the demo USB drives.
struct Fixture {
    test::TestDir dir;
    ui::Root root{ui::Theme::make(ui::Product::dub, ui::Mode::light)};
    Shell shell{root, {}, true};
    PostQueue posts;
    AppSettings settings;
    std::unique_ptr<DiscSource> source{make_demo_source(0)};

    /// Writes an image file of a number of bytes with a pattern, and gives its path.
    std::filesystem::path image(usize size) {
        const auto file = dir.path() / "image.img";
        std::string bytes(size, '\0');
        for (usize i = 0; i < size; ++i) {
            bytes[i] = static_cast<char>(i * 7 + 3);
        }
        std::ofstream(file, std::ios::binary) << bytes;
        return file;
    }

    /// Runs the worker job and the posted functions.
    void settle(UsbPage& page) {
        page.wait_for_worker();
        posts.drain();
    }
};

/// Checks the drive list and the state of the Write button.
TEST(UsbPage, ListsDrives) {
    Fixture f;
    UsbPage page(f.root, f.shell, f.posts.poster(), *f.source, f.settings);
    ASSERT_EQ(page.drives().size(), 2U);
    EXPECT_EQ(page.drive_model().row_count(), 2U);
    EXPECT_EQ(page.drive_model().cell(0, 0), "demo-usb-1");
    EXPECT_EQ(page.drive_model().cell(1, 2), "Memory card");
    EXPECT_TRUE(page.chosen().empty());
    EXPECT_FALSE(page.can_write());
    page.set_image(f.image(100000));
    f.settle(page);
    EXPECT_FALSE(page.can_write());
    page.choose_drives({"demo-usb-2", "not-a-drive"});
    ASSERT_EQ(page.chosen().size(), 1U);
    EXPECT_TRUE(page.can_write());
    page.refresh_drives();
    EXPECT_EQ(page.chosen().size(), 1U);
}

/// Writes an image to both demo drives and verifies them.
TEST(UsbPage, WritesAndVerifies) {
    Fixture f;
    UsbPage page(f.root, f.shell, f.posts.poster(), *f.source, f.settings);
    page.set_image(f.image(3 * 1024 * 1024 + 100));
    f.settle(page);
    page.choose_drives({"demo-usb-1", "demo-usb-2"});
    page.start_write();
    EXPECT_EQ(page.state(), UsbPage::State::writing);
    f.settle(page);
    EXPECT_EQ(page.state(), UsbPage::State::idle);
    ASSERT_TRUE(page.last_result().has_value());
    EXPECT_TRUE(page.last_result()->ok());
    ASSERT_EQ(page.last_result()->drives.size(), 2U);
    EXPECT_EQ(page.drive_model().cell(0, 5), "Written and verified");
    EXPECT_EQ(page.drive_model().cell(1, 5), "Written and verified");
    EXPECT_NE(page.notice_text().find("Written and verified: 2 drives"), std::string::npos) << page.notice_text();
}

/// Writes an image to the memory card, reads the card to a VHD file, and writes the VHD file to the USB stick.
TEST(UsbPage, ReadsADriveToAVirtualDisk) {
    Fixture f;
    UsbPage page(f.root, f.shell, f.posts.poster(), *f.source, f.settings);
    page.set_image(f.image(1024 * 1024 + 300));
    f.settle(page);
    page.choose_drives({"demo-usb-2"});
    page.start_write();
    f.settle(page);
    ASSERT_TRUE(page.last_result().has_value() && page.last_result()->ok());

    page.choose_drives({"demo-usb-1", "demo-usb-2"});
    EXPECT_FALSE(page.can_read());
    page.choose_drives({"demo-usb-2"});
    ASSERT_TRUE(page.can_read());
    const auto vhd = f.dir.path() / "card.vhd";
    page.start_read(vhd);
    EXPECT_EQ(page.state(), UsbPage::State::reading);
    f.settle(page);
    EXPECT_EQ(page.state(), UsbPage::State::idle);
    ASSERT_TRUE(page.last_read().has_value()) << page.notice_text();
    EXPECT_TRUE(page.last_read()->verified);
    EXPECT_EQ(page.last_read()->bytes, u64{8} << 20U);
    EXPECT_NE(page.notice_text().find("Read and verified"), std::string::npos) << page.notice_text();

    page.set_image(vhd);
    f.settle(page);
    ASSERT_TRUE(page.facts().has_value());
    EXPECT_EQ(page.facts()->virtual_disk, "VHD");
    page.choose_drives({"demo-usb-1"});
    page.start_write();
    f.settle(page);
    ASSERT_TRUE(page.last_result().has_value()) << page.notice_text();
    EXPECT_TRUE(page.last_result()->ok());
    // A VHD rounds its size up to its geometry, so the written image can end with some more zeros.
    EXPECT_GE(page.last_result()->image_bytes, u64{8} << 20U);
}

/// An image larger than a drive fails before the write, and no verify gives "Written".
TEST(UsbPage, TooLargeAndNoVerify) {
    Fixture f;
    UsbPage page(f.root, f.shell, f.posts.poster(), *f.source, f.settings);
    page.set_image(f.image(9 * 1024 * 1024));
    f.settle(page);
    page.choose_drives({"demo-usb-2"});
    page.start_write();
    f.settle(page);
    EXPECT_FALSE(page.last_result().has_value());
    EXPECT_NE(page.notice_text().find("The write failed"), std::string::npos) << page.notice_text();
    EXPECT_EQ(page.drive_model().cell(1, 5), "Not written");

    page.set_verify(false);
    EXPECT_FALSE(f.settings.usb_verify);
    page.choose_drives({"demo-usb-1"});
    page.start_write();
    f.settle(page);
    ASSERT_TRUE(page.last_result().has_value());
    EXPECT_EQ(page.drive_model().cell(0, 5), "Written");
    EXPECT_NE(page.notice_text().find("Written: 1 drive"), std::string::npos) << page.notice_text();
}

/// Reads the facts of a bootable ISO, selects the UEFI mode, and makes the demo stick bootable.
TEST(UsbPage, MakesUefiDrive) {
    Fixture f;
    const auto tree = f.dir.path() / "tree";
    std::filesystem::create_directories(tree / "EFI" / "BOOT");
    std::ofstream(tree / "EFI" / "BOOT" / "BOOTX64.EFI") << std::string(5000, 'x');
    std::ofstream(tree / "readme.txt") << "Boot me";
    DataBuildSettings build;
    build.sources = {tree};
    build.output = f.dir.path() / "live.iso";
    build.label = "LIVE";
    build.systems = FileSystems::iso9660_joliet;
    ASSERT_TRUE(build_data_image(build).ok());

    UsbPage page(f.root, f.shell, f.posts.poster(), *f.source, f.settings);
    page.set_image(build.output);
    EXPECT_EQ(page.state(), UsbPage::State::checking);
    EXPECT_FALSE(page.can_write());
    f.settle(page);
    ASSERT_TRUE(page.facts().has_value());
    EXPECT_EQ(page.facts()->efi_loader, "EFI/BOOT/BOOTX64.EFI");
    EXPECT_EQ(page.mode(), UsbWriteMode::uefi);
    page.choose_drives({"demo-usb-1"});
    page.start_write();
    f.settle(page);
    ASSERT_TRUE(page.last_result().has_value());
    EXPECT_EQ(page.last_result()->mode, UsbWriteMode::uefi);
    EXPECT_TRUE(page.last_result()->ok());
    EXPECT_NE(page.notice_text().find("(of the files)"), std::string::npos) << page.notice_text();

    // The memory card is too small for FAT32.
    page.choose_drives({"demo-usb-2"});
    page.start_write();
    f.settle(page);
    EXPECT_NE(page.notice_text().find("The write failed"), std::string::npos) << page.notice_text();
    page.set_mode(UsbWriteMode::as_is);
    EXPECT_EQ(page.mode(), UsbWriteMode::as_is);
}

}  // namespace
}  // namespace dc::dub::app
