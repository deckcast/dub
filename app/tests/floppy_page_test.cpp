// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/base/types.hpp>
#include <deckcast/fs/fat_image.hpp>

#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include "app_settings.hpp"
#include "floppy_page.hpp"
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

/// The window parts that the page needs.
struct Fixture {
    test::TestDir dir;
    ui::Root root{ui::Theme::make(ui::Product::dub, ui::Mode::light)};
    Shell shell{root, {}, true};
    AppSettings settings;
};

/// Makes an image, injects a tree, opens folders, renames, deletes, saves as IMZ and opens the file again.
TEST(FloppyPage, MakesChangesAndSavesAnImage) {
    Fixture f;
    put(f.dir.path() / "Kit" / "Kick drum.raw", 2000);
    put(f.dir.path() / "Kit" / "Snares" / "SN1.RAW", 900);
    put(f.dir.path() / "readme.txt", 10);
    FloppyPage page(f.root, f.shell, f.settings);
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

    FloppyPage other(f.root, f.shell, f.settings);
    other.open_image(file);
    ASSERT_TRUE(other.image().has_value());
    EXPECT_EQ(other.image()->bytes(), page.image()->bytes());
    EXPECT_EQ(other.row_names(), (std::vector<std::string>{"Kit", "readme.txt"}));
}

/// Shows an error for a file that is not a floppy image, and loads and saves the boot sector.
TEST(FloppyPage, ShowsErrorsAndHandlesTheBootSector) {
    Fixture f;
    put(f.dir.path() / "bad.img", 1000);
    FloppyPage page(f.root, f.shell, f.settings);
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

}  // namespace
}  // namespace dc::dub::app
