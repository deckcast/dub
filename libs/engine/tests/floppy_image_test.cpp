// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <gtest/gtest.h>

#include <deckcast/base/types.hpp>
#include <deckcast/dub/floppy_image.hpp>
#include <deckcast/dub/image_browse.hpp>

#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include "test_dir.hpp"

namespace dc::dub {
namespace {

/// Writes bytes to a file.
void write_bytes(const std::filesystem::path& file, const std::vector<u8>& bytes) {
    std::ofstream out(file, std::ios::binary);
    out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
}

/// Gives the names of a folder of the image, in the order of list().
std::vector<std::string> names(const FloppyImage& image, std::string_view folder) {
    std::vector<std::string> out;
    auto listed = image.list(folder);
    EXPECT_TRUE(listed.ok()) << (listed.ok() ? "" : listed.error().message);
    if (listed.ok()) {
        for (const auto& e : listed.value()) {
            out.push_back(e.name);
        }
    }
    return out;
}

/// Makes a source tree with a long name, a folder and a subfolder.
std::filesystem::path make_tree(const std::filesystem::path& root) {
    const auto top = root / "Drum kit";
    std::filesystem::create_directories(top / "Snares");
    write_bytes(top / "Kick with a long name.raw", std::vector<u8>(3000, 0x11));
    write_bytes(top / "Snares" / "SNARE1.RAW", std::vector<u8>(700, 0x22));
    write_bytes(top / "empty.txt", {});
    return top;
}

/// Tells the known extensions and the IMZ kind.
TEST(FloppyImage, KnowsTheFileKinds) {
    EXPECT_TRUE(is_floppy_image_file("a.IMA"));
    EXPECT_TRUE(is_floppy_image_file("a.vfd"));
    EXPECT_TRUE(is_floppy_image_file("a.Imz"));
    EXPECT_FALSE(is_floppy_image_file("a.iso"));
    EXPECT_EQ(floppy_file_kind("A.IMZ"), FloppyFileKind::imz);
    EXPECT_EQ(floppy_file_kind("a.img"), FloppyFileKind::sectors);
    EXPECT_TRUE(is_floppy_image_file("a.ST"));
    EXPECT_TRUE(is_floppy_image_file("a.msa"));
    EXPECT_EQ(floppy_file_kind("a.MSA"), FloppyFileKind::msa);
    EXPECT_EQ(floppy_file_kind("a.st"), FloppyFileKind::sectors);
    EXPECT_TRUE(is_floppy_image_file("a.D88"));
    EXPECT_TRUE(is_floppy_image_file("a.98d"));
    EXPECT_TRUE(is_floppy_image_file("a.fdi"));
    EXPECT_EQ(floppy_file_kind("a.d77"), FloppyFileKind::d88);
    EXPECT_EQ(floppy_file_kind("a.FDI"), FloppyFileKind::fdi);
    EXPECT_EQ(floppy_file_kind("a.scp"), FloppyFileKind::scp);
}

/// Makes an image, injects a tree, saves it as IMA, IMZ, ST, MSA, D88 and FDI, opens each one (also in the image
/// browser) and extracts the tree again.
TEST(FloppyImage, InjectsSavesOpensAndExtracts) {
    test::TestDir dir;
    const auto tree = make_tree(dir.path() / "source");
    auto made = FloppyImage::create("1.44 MB", {"SAMPLES", 0x1234, "MSDOS5.0"});
    ASSERT_TRUE(made.ok());
    FloppyImage image = std::move(made).value();
    EXPECT_TRUE(image.changed());
    ASSERT_TRUE(image.inject(tree, "/").ok());
    EXPECT_EQ(names(image, "/"), std::vector<std::string>{"Drum kit"});
    EXPECT_EQ(names(image, "/Drum kit"),
              (std::vector<std::string>{"Snares", "Kick with a long name.raw", "empty.txt"}));
    EXPECT_EQ(names(image, "/Drum kit/Snares"), std::vector<std::string>{"SNARE1.RAW"});
    EXPECT_EQ(image.label(), "SAMPLES");

    for (const char* name : {"disk.ima", "disk.imz", "disk.st", "disk.msa", "disk.d88", "disk.fdi"}) {
        const auto file = dir.path() / name;
        ASSERT_TRUE(image.save(file).ok()) << name;
        EXPECT_FALSE(image.changed());
        EXPECT_EQ(image.file(), file);
        auto opened = FloppyImage::open(file);
        ASSERT_TRUE(opened.ok()) << name << ": " << (opened.ok() ? "" : opened.error().message);
        EXPECT_EQ(opened.value().bytes(), image.bytes()) << name;
        ASSERT_NE(opened.value().format(), nullptr);
        EXPECT_EQ(opened.value().format()->name, "1.44 MB");
        auto browser = open_image_browser(file);
        ASSERT_TRUE(browser.ok()) << name << ": " << (browser.ok() ? "" : browser.error().message);
        auto root = browser.value()->list("/");
        ASSERT_TRUE(root.ok()) << name;
        ASSERT_EQ(root.value().size(), 1u) << name;
        EXPECT_EQ(root.value()[0].name, "Drum kit") << name;

        const auto out = dir.path() / (std::string("out_") + name);
        ASSERT_TRUE(opened.value().extract("/Drum kit", out).ok());
        EXPECT_EQ(test::read_file(out / "Drum kit" / "Kick with a long name.raw"), std::vector<u8>(3000, 0x11));
        EXPECT_EQ(test::read_file(out / "Drum kit" / "Snares" / "SNARE1.RAW"), std::vector<u8>(700, 0x22));
        EXPECT_TRUE(std::filesystem::exists(out / "Drum kit" / "empty.txt"));
        EXPECT_EQ(opened.value().extract("/Drum kit", out).error().code, ErrorCode::conflict);
        EXPECT_TRUE(opened.value().extract("/Drum kit", out, true).ok());
    }
}

/// Deletes, renames, makes folders, sets the label and replaces the boot code.
TEST(FloppyImage, ChangesFilesLabelAndBootSector) {
    test::TestDir dir;
    const auto tree = make_tree(dir.path() / "source");
    auto made = FloppyImage::create("720 KB");
    ASSERT_TRUE(made.ok());
    FloppyImage image = std::move(made).value();
    const u64 empty_free = image.free_bytes();
    ASSERT_TRUE(image.inject(tree, "").ok());
    EXPECT_LT(image.free_bytes(), empty_free);
    EXPECT_EQ(image.inject(tree, "/").error().code, ErrorCode::conflict);
    EXPECT_TRUE(image.inject(tree / "Snares" / "SNARE1.RAW", "/Drum kit/Snares", true).ok());
    EXPECT_EQ(image.inject(tree, "/Missing").error().code, ErrorCode::not_found);

    ASSERT_TRUE(image.make_folder("/A/B/C").ok());
    EXPECT_EQ(names(image, "/A/B"), std::vector<std::string>{"C"});
    ASSERT_TRUE(image.rename("/Drum kit/empty.txt", "Notes for the kit.txt").ok());
    EXPECT_EQ(names(image, "/Drum kit"),
              (std::vector<std::string>{"Snares", "Kick with a long name.raw", "Notes for the kit.txt"}));
    ASSERT_TRUE(image.remove("/Drum kit").ok());
    ASSERT_TRUE(image.remove("/A").ok());
    EXPECT_TRUE(names(image, "/").empty());
    EXPECT_EQ(image.free_bytes(), empty_free);

    ASSERT_TRUE(image.set_label("my disk").ok());
    EXPECT_EQ(image.label(), "MY DISK");

    std::vector<u8> boot(512, 0x90);
    boot[510] = 0x55;
    boot[511] = 0xAA;
    write_bytes(dir.path() / "boot.bin", boot);
    const std::vector<u8> bpb(image.bytes().begin() + 3, image.bytes().begin() + 62);
    ASSERT_TRUE(image.load_boot_sector(dir.path() / "boot.bin").ok());
    EXPECT_EQ(std::vector<u8>(image.bytes().begin() + 3, image.bytes().begin() + 62), bpb);
    EXPECT_EQ(image.bytes()[100], 0x90);
    ASSERT_TRUE(image.save_boot_sector(dir.path() / "saved.bin").ok());
    EXPECT_EQ(test::read_file(dir.path() / "saved.bin"),
              std::vector<u8>(image.bytes().begin(), image.bytes().begin() + 512));
    write_bytes(dir.path() / "short.bin", std::vector<u8>(100, 0));
    EXPECT_EQ(image.load_boot_sector(dir.path() / "short.bin").error().code, ErrorCode::invalid_argument);
}

/// Refuses a format name that is not in the table and a file without FAT.
TEST(FloppyImage, RefusesBadInput) {
    test::TestDir dir;
    EXPECT_EQ(FloppyImage::create("3 MB").error().code, ErrorCode::not_found);
    write_bytes(dir.path() / "zero.img", std::vector<u8>(1474560, 0));
    EXPECT_FALSE(FloppyImage::open(dir.path() / "zero.img").ok());
    EXPECT_FALSE(FloppyImage::open(dir.path() / "missing.img").ok());
}

}  // namespace
}  // namespace dc::dub
