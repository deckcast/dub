// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/base/types.hpp>
#include <deckcast/formats/wav.hpp>
#include <deckcast/fs/fat_image.hpp>

#include <gtest/gtest.h>

#include <chrono>
#include <deque>
#include <filesystem>
#include <fstream>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "app_settings.hpp"
#include "floppy_page.hpp"
#include "greaseweazle_emulator.hpp"
#include "post_queue.hpp"
#include "shell.hpp"
#include "test_dir.hpp"

namespace dc::dub::app {
namespace {

/// Writes a file of a number of bytes.
void put(const std::filesystem::path& file, usize bytes) {
    std::filesystem::create_directories(file.parent_path());
    std::ofstream(file, std::ios::binary) << std::string(bytes, 'f');
}

/// Gives the index of a floppy format by its name.
usize format_index(std::string_view name) {
    const auto formats = fs::floppy_formats();
    for (usize i = 0; i < formats.size(); ++i) {
        if (formats[i].name == name) {
            return i;
        }
    }
    return formats.size();
}

using test::PostQueue;

/// The window parts that the page needs.
struct Fixture {
    test::TestDir dir;
    ui::Root root{ui::Theme::make(ui::Product::dub, ui::Mode::light)};
    Shell shell{root, {}, true};
    AppSettings settings;
    PostQueue posts;
};

/// Makes an image, injects a tree, opens folders, renames, deletes, saves as IMZ and opens the file again.
TEST(FloppyPage, MakesChangesAndSavesAnImage) {
    Fixture f;
    put(f.dir.path() / "Kit" / "Kick drum.raw", 2000);
    put(f.dir.path() / "Kit" / "Snares" / "SN1.RAW", 900);
    put(f.dir.path() / "readme.txt", 10);
    FloppyPage page(f.root, f.shell, f.posts.poster(), f.settings);
    EXPECT_FALSE(page.image().has_value());

    page.new_image(format_index("720 KB"), "SOUNDS");
    ASSERT_TRUE(page.image().has_value());
    EXPECT_NE(page.status_text().find("720 KB, FAT12"), std::string::npos);
    EXPECT_NE(page.status_text().find("label SOUNDS"), std::string::npos);
    EXPECT_NE(page.status_text().find("not saved"), std::string::npos);

    page.inject({f.dir.path() / "Kit", f.dir.path() / "readme.txt"});
    EXPECT_EQ(page.row_names(), (std::vector<std::string>{"Kit", "readme.txt"}));
    page.activate_row(0);
    EXPECT_EQ(page.folder(), "/Kit");
    EXPECT_EQ(page.row_names(), (std::vector<std::string>{"Snares", "Kick drum.raw"}));
    page.select_row(1);
    page.rename_selected("Kick.raw");
    EXPECT_EQ(page.row_names(), (std::vector<std::string>{"Snares", "Kick.raw"}));
    page.make_folder("Toms");
    EXPECT_EQ(page.row_names(), (std::vector<std::string>{"Snares", "Toms", "Kick.raw"}));
    page.select_row(0);
    page.extract_selected(f.dir.path() / "out");
    EXPECT_TRUE(std::filesystem::exists(f.dir.path() / "out" / "Snares" / "SN1.RAW"));
    page.delete_selected();
    EXPECT_EQ(page.row_names(), (std::vector<std::string>{"Toms", "Kick.raw"}));
    page.go_up();
    EXPECT_EQ(page.folder(), "/");

    page.inject({f.dir.path() / "readme.txt"});
    EXPECT_NE(page.notice_text().find("Not injected"), std::string::npos);
    page.set_label("NEW LABEL");
    EXPECT_NE(page.status_text().find("label NEW LABEL"), std::string::npos);

    const auto file = f.dir.path() / "sounds.imz";
    page.save_image(file);
    EXPECT_NE(page.notice_text().find("Saved"), std::string::npos);
    EXPECT_FALSE(page.image()->changed());

    FloppyPage other(f.root, f.shell, f.posts.poster(), f.settings);
    other.open_image(file);
    ASSERT_TRUE(other.image().has_value());
    EXPECT_EQ(other.image()->bytes(), page.image()->bytes());
    EXPECT_EQ(other.row_names(), (std::vector<std::string>{"Kit", "readme.txt"}));
}

/// Shows an error for a file that is not a floppy image, and loads and saves the boot sector.
TEST(FloppyPage, ShowsErrorsAndHandlesTheBootSector) {
    Fixture f;
    put(f.dir.path() / "bad.img", 1000);
    FloppyPage page(f.root, f.shell, f.posts.poster(), f.settings);
    page.open_image(f.dir.path() / "bad.img");
    EXPECT_FALSE(page.image().has_value());
    EXPECT_NE(page.notice_text().find("could not be opened"), std::string::npos);

    page.new_image(format_index("1.44 MB"), "");
    std::vector<char> boot(512, '\x90');
    boot[510] = '\x55';
    boot[511] = '\xAA';
    std::ofstream(f.dir.path() / "boot.bin", std::ios::binary).write(boot.data(), 512);
    page.load_boot_sector(f.dir.path() / "boot.bin");
    EXPECT_NE(page.notice_text().find("Boot sector loaded"), std::string::npos);
    EXPECT_EQ(page.image()->bytes()[200], 0x90);
    page.save_boot_sector(f.dir.path() / "saved.bin");
    EXPECT_EQ(std::filesystem::file_size(f.dir.path() / "saved.bin"), 512U);
}

/// Reads a disk from an emulated Greaseweazle board into a new image, then writes the changed image back.
TEST(FloppyPage, ReadsAndWritesADisk) {
    Fixture f;
    fs::test::GwEmulatorState board;
    /// Opens the emulated board on any port.
    set_greaseweazle_opener([&board](const std::string&) {
        return fs::Greaseweazle::open(std::make_unique<fs::test::GwEmulatorPort>(board));
    });
    auto source = FloppyImage::create("720 KB", {"ONDISK", 0x42, "MSDOS5.0"});
    ASSERT_TRUE(source.ok());
    fs::test::load_gw_disk(board, fs::track_geometry(*fs::find_floppy_format("720 KB")).value(),
                           source.value().bytes());

    FloppyPage page(f.root, f.shell, f.posts.poster(), f.settings);
    EXPECT_EQ(page.adapter_names().front(), "First Greaseweazle");
    page.start_read();
    EXPECT_TRUE(page.busy());
    page.wait_for_worker();
    f.posts.drain();
    EXPECT_FALSE(page.busy());
    ASSERT_TRUE(page.image().has_value()) << page.notice_text();
    EXPECT_EQ(page.image()->label(), "ONDISK");
    EXPECT_NE(page.notice_text().find("Read the 720 KB disk"), std::string::npos) << page.notice_text();
    // The read keeps where each sector is, so that the sector map shows the read quality.
    EXPECT_EQ(page.image()->flux_map().count(fs::FluxSectorState::good), 1440U);
    const auto maps = page.sector_maps();
    ASSERT_EQ(maps.size(), 2U);
    EXPECT_EQ(maps[0]->title(), "Read quality");

    page.set_label("CHANGED");
    page.start_write();
    page.wait_for_worker();
    f.posts.drain();
    EXPECT_NE(page.notice_text().find("Wrote and verified"), std::string::npos) << page.notice_text();
    EXPECT_EQ(board.writes, 160);

    board.write_protected = true;
    page.start_write();
    page.wait_for_worker();
    f.posts.drain();
    EXPECT_NE(page.notice_text().find("could not be written"), std::string::npos) << page.notice_text();
    set_greaseweazle_opener({});
}

/// Runs the posted functions until the batch waits for the disk with the number, or for at most 60 s.
bool wait_for_request(FloppyPage& page, PostQueue& posts, u32 number) {
    // A whole disk read of the emulated board takes more than 10 s in the ASan build, so wait up to 60 s.
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(60);
    while (std::chrono::steady_clock::now() < deadline) {
        posts.drain();
        if (page.waiting_disk() == number) {
            posts.drain();
            return true;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    return false;
}

/// Reads two disks from an emulated board in a batch: the page asks for each disk and waits for Next disk. A second
/// batch with no count stops with Cancel while it waits.
TEST(FloppyPage, ReadsABatchOfDisks) {
    Fixture f;
    fs::test::GwEmulatorState board;
    /// Opens the emulated board on any port.
    set_greaseweazle_opener([&board](const std::string&) {
        return fs::Greaseweazle::open(std::make_unique<fs::test::GwEmulatorPort>(board));
    });
    auto source = FloppyImage::create("720 KB", {"BATCH", 0x42, "MSDOS5.0"});
    ASSERT_TRUE(source.ok());
    fs::test::load_gw_disk(board, fs::track_geometry(*fs::find_floppy_format("720 KB")).value(),
                           source.value().bytes());

    FloppyPage page(f.root, f.shell, f.posts.poster(), f.settings);
    page.next_disk();  // No batch waits: nothing happens.
    page.start_batch(f.dir.path() / "disk##.img", 3, 2);
    EXPECT_TRUE(page.busy());
    ASSERT_TRUE(wait_for_request(page, f.posts, 3));
    EXPECT_NE(page.notice_text().find("Put disk 3 in the drive"), std::string::npos) << page.notice_text();
    page.next_disk();
    ASSERT_TRUE(wait_for_request(page, f.posts, 4));
    EXPECT_NE(page.batch_text().find("disk03.img: saved (label BATCH)"), std::string::npos) << page.batch_text();
    page.next_disk();
    page.wait_for_worker();
    f.posts.drain();
    EXPECT_FALSE(page.busy());
    EXPECT_NE(page.notice_text().find("Saved 2 disks"), std::string::npos) << page.notice_text();
    EXPECT_TRUE(std::filesystem::exists(f.dir.path() / "disk03.img"));
    EXPECT_TRUE(std::filesystem::exists(f.dir.path() / "disk04.img"));

    page.start_batch(f.dir.path() / "more###.img", 1, 0);
    ASSERT_TRUE(wait_for_request(page, f.posts, 1));
    page.cancel_drive();
    page.wait_for_worker();
    f.posts.drain();
    EXPECT_FALSE(page.busy());
    EXPECT_EQ(page.waiting_disk(), 0U);
    EXPECT_NE(page.notice_text().find("Saved 0 disks"), std::string::npos) << page.notice_text();
    EXPECT_FALSE(std::filesystem::exists(f.dir.path() / "more001.img"));

    page.start_batch({}, 1, 1);
    EXPECT_FALSE(page.busy());
    EXPECT_NE(page.notice_text().find("Give the names"), std::string::npos) << page.notice_text();
    set_greaseweazle_opener({});
}

/// Makes an Amiga image and a C64 image in the "Other computer" row from chosen files. The C64 disk takes the files
/// of a chosen folder and refuses a folder in that folder.
TEST(FloppyPage, MakesImagesOfOtherComputers) {
    Fixture f;
    FloppyPage page(f.root, f.shell, f.posts.poster(), f.settings);
    ASSERT_EQ(page.other_system_names().size(), disk_makers().size());
    EXPECT_EQ(page.other_system_names()[0], "Commodore Amiga");
    EXPECT_EQ(page.other_format_names().size(), 4U);
    const auto src = f.dir.path() / "src";
    std::filesystem::create_directories(src / "S");
    {
        std::ofstream(src / "S" / "Startup-Sequence") << "echo hello\n";
        std::ofstream(src / "README") << "hi\n";
    }
    page.add_other_sources({src / "README", src / "S"});
    EXPECT_EQ(page.other_sources().size(), 2U);
    page.select_other_format(2);  // 1.76 MB FFS.
    ASSERT_TRUE(page.make_other_image(f.dir.path() / "work.adf")) << page.notice_text();
    EXPECT_EQ(std::filesystem::file_size(f.dir.path() / "work.adf"), 1802240U);
    EXPECT_NE(page.notice_text().find("Made work.adf"), std::string::npos) << page.notice_text();

    page.select_other_system(2);  // Commodore 64.
    EXPECT_EQ(page.other_format_names().size(), 1U);
    // A disk without folders takes the files of a chosen folder.
    ASSERT_TRUE(page.make_other_image(f.dir.path() / "c64.d64")) << page.notice_text();
    EXPECT_EQ(std::filesystem::file_size(f.dir.path() / "c64.d64"), 174848U);
    std::filesystem::create_directories(src / "S" / "DEEP");
    EXPECT_FALSE(page.make_other_image(f.dir.path() / "bad.d64"));
    EXPECT_FALSE(std::filesystem::exists(f.dir.path() / "bad.d64"));
    EXPECT_NE(page.notice_text().find("folder in a folder"), std::string::npos) << page.notice_text();
    page.clear_other_sources();
    EXPECT_TRUE(page.other_sources().empty());
}

/// Makes a Fairlight disk from a WAV file. The notice tells that the sound was cut.
TEST(FloppyPage, MakesASamplerDisk) {
    Fixture f;
    FloppyPage page(f.root, f.shell, f.posts.poster(), f.settings);
    EXPECT_EQ(page.other_system_names()[7], "Fairlight CMI");
    formats::PcmAudio audio;
    audio.channels = 1;
    audio.samples.assign(usize{44100} * 2, 0.25F);
    ASSERT_TRUE(formats::write_wav(f.dir.path() / "pad.wav", audio, formats::SampleFormat::int16).ok());
    page.select_other_system(7);
    page.add_other_sources({f.dir.path() / "pad.wav"});
    ASSERT_TRUE(page.make_other_image(f.dir.path() / "cmi.img")) << page.notice_text();
    EXPECT_EQ(std::filesystem::file_size(f.dir.path() / "cmi.img"), 512512U);
    EXPECT_NE(page.notice_text().find("pad was cut from 2.00 s to 1.16 s"), std::string::npos) << page.notice_text();
}

}  // namespace
}  // namespace dc::dub::app
