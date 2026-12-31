// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/base/path.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/dub/fs_jobs.hpp>
#include <deckcast/formats/wav.hpp>
#include <deckcast/fs/block_sink.hpp>
#include <deckcast/fs/disc_image.hpp>
#include <deckcast/fs/disc_keys.hpp>
#include <deckcast/fs/dmg.hpp>
#include <deckcast/fs/fat32.hpp>
#include <deckcast/fs/iso_builder.hpp>
#include <deckcast/fs/removable_drive.hpp>
#include <deckcast/fs/session_scan.hpp>
#include <deckcast/fs/virtual_disk.hpp>
#include <deckcast/ui/image.hpp>

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <deque>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <memory>
#include <mutex>
#include <span>
#include <string>
#include <vector>

#include "app_settings.hpp"
#include "disc_source.hpp"
#include "emu_bank_writer.hpp"
#include "encrypted_disc_images.hpp"
#include "explore_files_page.hpp"
#include "iso_builder.hpp"
#include "post_queue.hpp"
#include "shell.hpp"
#include "test_dir.hpp"

namespace dc::dub::app {
namespace {

using test::PostQueue;

/// Reads all bytes of a file.
std::vector<u8> read_all(const std::filesystem::path& file) {
    std::ifstream in(file, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

/// Writes an ISO file with Joliet names: "/Music/Album/01 Intro.flac" (6000 bytes), "/Music/notes.txt" (5 bytes)
/// and "/readme.txt" (3 bytes).
void make_iso(const std::filesystem::path& file) {
    fs::IsoBuilder builder;
    fs::DateTime date;
    date.year = 2026;
    date.month = 12;
    date.day = 14;
    date.hour = 9;
    date.minute = 30;
    ASSERT_TRUE(
        builder.add_file("/Music/Album/01 Intro.flac", 6000, date, fs::bytes_reader(std::vector<u8>(6000, 'f'))).ok());
    ASSERT_TRUE(builder.add_file("/Music/notes.txt", 5, date, fs::bytes_reader(std::vector<u8>(5, 'n'))).ok());
    ASSERT_TRUE(builder.add_file("/readme.txt", 3, date, fs::bytes_reader(std::vector<u8>(3, 'r'))).ok());
    fs::IsoBuildOptions options;
    options.header.label = "EXPLORE";
    auto sink = fs::FileSink::create(file, 2048);
    ASSERT_TRUE(sink.ok());
    ASSERT_TRUE(builder.build(*sink.value(), options).ok());
}

/// The window parts that the page needs.
struct Fixture {
    test::TestDir dir;
    ui::Root root{ui::Theme::make(ui::Product::dub, ui::Mode::light)};
    Shell shell{root, {}, true};
    PostQueue posts;
    AppSettings settings;
    std::unique_ptr<DiscSource> source{make_demo_source(0)};

    /// Opens an image in the page and waits for the worker.
    void open(ExploreFilesPage& page, const std::filesystem::path& image) {
        page.open_image(image);
        page.wait_for_worker();
        posts.drain();
    }

    /// Waits for an extract.
    void finish(ExploreFilesPage& page) {
        page.wait_for_worker();
        posts.drain();
    }
};

/// Writes a VHD (or with raw, a plain image file) of a hard disk with three partitions: 1 (1 MiB) has an NTFS boot
/// sector, 2 and 3 (40 MiB each) have FAT32 volumes "ONE" and "TWO" with the file "/hello.txt".
void make_disk(const std::filesystem::path& file, bool raw = false) {
    constexpr u32 kPart = 40 * 2048;  // The sectors of a FAT32 partition.
    fs::MemoryDrive drive(u64{2048 + 2048 + 2 * kPart} * 512);
    const std::string hello = "hello";
    /// Copies the bytes of the file.
    const fs::FatReader read = [&hello](u64, std::span<u8> out) {
        std::copy_n(hello.begin(), out.size(), out.begin());
        return Result<void>{};
    };
    std::vector<fs::FatNode> nodes{{"hello.txt", false, hello.size(), {}, read}};
    const std::array<fs::MbrPartition, 3> parts{{
        {0x07, false, 2048, 2048},
        {0x0C, false, 4096, kPart},
        {0x0C, false, 4096 + kPart, kPart},
    }};
    for (usize i = 1; i < parts.size(); ++i) {
        fs::Fat32Options options;
        options.label = i == 1 ? "ONE" : "TWO";
        options.hidden_sectors = parts[i].first;
        ASSERT_TRUE(fs::write_fat32(drive, u64{parts[i].first} * 512, u64{kPart} * 512, nodes, options).ok());
    }
    auto mbr = fs::make_mbr(parts, fs::no_bios_boot_code(), 0x2026);
    ASSERT_TRUE(mbr.ok());
    std::copy(mbr.value().begin(), mbr.value().end(), drive.bytes().begin());
    const std::string ntfs = "\xEB\x52\x90NTFS    ";
    std::copy(ntfs.begin(), ntfs.end(), drive.bytes().begin() + 2048 * 512);
    if (raw) {
        std::ofstream out(file, std::ios::binary);
        out.write(reinterpret_cast<const char*>(drive.bytes().data()), static_cast<std::streamsize>(drive.size()));
        return;
    }
    fs::MemorySource source(drive.bytes(), 512);
    fs::VirtualDiskOptions vhd;
    vhd.format = fs::VirtualDiskFormat::vhd;
    ASSERT_TRUE(fs::write_virtual_disk(file, source, vhd).ok());
}

/// Lists the partitions of a hard disk image, opens the first FAT partition, then another one, and tells that it
/// cannot read the NTFS partition.
TEST(ExploreFilesPage, OpensThePartitionsOfAHardDisk) {
    Fixture f;
    ExploreFilesPage page(f.root, f.shell, f.posts.poster(), *f.source, f.settings);
    make_disk(f.dir.path() / "disk.vhd");
    EXPECT_FALSE(page.shows_partitions());
    f.open(page, f.dir.path() / "disk.vhd");
    ASSERT_EQ(page.state(), ExploreFilesPage::State::ready) << page.notice_text();
    EXPECT_TRUE(page.shows_partitions());
    ASSERT_EQ(page.partitions().size(), 3U);
    EXPECT_EQ(page.partitions()[0].file_system, "NTFS");
    EXPECT_FALSE(page.partitions()[0].readable);
    EXPECT_EQ(describe_browse(*page.info()), "VHD · partition 2 of 3 · FAT32 · ONE");
    EXPECT_EQ(page.destination(), f.dir.path() / "disk partition 2");
    ASSERT_EQ(page.file_model().row_count(), 1U);
    EXPECT_EQ(page.file_model().cell(0, 0), "hello.txt");

    page.open_partition(3);
    f.finish(page);
    ASSERT_EQ(page.state(), ExploreFilesPage::State::ready) << page.notice_text();
    EXPECT_EQ(page.info()->label, "TWO");
    EXPECT_EQ(page.info()->partition, 3);

    page.open_partition(1);
    f.finish(page);
    EXPECT_EQ(page.state(), ExploreFilesPage::State::empty);
    EXPECT_NE(page.notice_text().find("NTFS"), std::string::npos) << page.notice_text();
    EXPECT_TRUE(page.shows_partitions());

    page.open_partition(2);
    f.finish(page);
    ASSERT_EQ(page.state(), ExploreFilesPage::State::ready) << page.notice_text();
    EXPECT_EQ(page.info()->label, "ONE");
}

/// Lists all file systems of a disc image with ISO 9660, two Joliet descriptors and ISO 9660:1999, and shows the files
/// of the selected one.
TEST(ExploreFilesPage, ShowsEachFileSystemOfADisc) {
    Fixture f;
    ExploreFilesPage page(f.root, f.shell, f.posts.poster(), *f.source, f.settings);
    const auto image = f.dir.path() / "disc.iso";
    {
        const auto bytes = fs::test::build_iso_with_four_trees();
        std::ofstream(image, std::ios::binary)
            .write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    }
    EXPECT_FALSE(page.shows_volumes());
    f.open(page, image);
    ASSERT_EQ(page.state(), ExploreFilesPage::State::ready) << page.notice_text();
    EXPECT_TRUE(page.shows_volumes());
    EXPECT_FALSE(page.shows_partitions());
    ASSERT_EQ(page.volumes().size(), 4U);
    EXPECT_EQ(page.info()->volume, 2);
    EXPECT_EQ(page.destination(), f.dir.path() / "disc");

    const std::array<std::string, 4> names{"README.TXT", "A long name of the file.txt", "Readme.txt", "README.TXT"};
    for (const int number : {1, 3, 4, 2}) {
        SCOPED_TRACE(number);
        page.open_volume(number);
        f.finish(page);
        ASSERT_EQ(page.state(), ExploreFilesPage::State::ready) << page.notice_text();
        EXPECT_EQ(page.info()->volume, number);
        ASSERT_EQ(page.file_model().row_count(), 1U);
        EXPECT_EQ(page.file_model().cell(0, 0), names[static_cast<usize>(number) - 1]);
    }
    page.open_volume(1);
    f.finish(page);
    EXPECT_EQ(page.destination(), f.dir.path() / "disc ISO 9660 1");

    // The list stays when a file system does not open.
    page.open_volume(9);
    f.finish(page);
    EXPECT_EQ(page.state(), ExploreFilesPage::State::empty);
    EXPECT_TRUE(page.shows_volumes());
    page.open_volume(3);
    f.finish(page);
    EXPECT_EQ(page.state(), ExploreFilesPage::State::ready) << page.notice_text();
}

/// Opens an ISO file, goes into a folder and back, and shows the rows.
TEST(ExploreFilesPage, OpensAnImageAndItsFolders) {
    Fixture f;
    ExploreFilesPage page(f.root, f.shell, f.posts.poster(), *f.source, f.settings);
    EXPECT_EQ(page.state(), ExploreFilesPage::State::empty);
    make_iso(f.dir.path() / "disc.iso");
    f.open(page, f.dir.path() / "disc.iso");
    ASSERT_EQ(page.state(), ExploreFilesPage::State::ready) << page.notice_text();
    ASSERT_TRUE(page.info().has_value());
    EXPECT_EQ(describe_browse(*page.info()), "ISO · session 1 of 1 · Joliet · EXPLORE");
    EXPECT_EQ(page.destination(), f.dir.path() / "disc");

    const auto& model = page.file_model();
    ASSERT_EQ(model.row_count(), 2U);
    EXPECT_EQ(model.cell(0, 0), "Music");
    EXPECT_EQ(model.cell(0, 3), "Folder");
    EXPECT_EQ(model.cell(1, 0), "readme.txt");
    EXPECT_EQ(model.cell(1, 1), "3 bytes");
    EXPECT_EQ(model.cell(1, 2), "2026-12-14 09:30");

    page.activate_row(0);
    EXPECT_EQ(page.folder(), "/Music");
    ASSERT_EQ(model.row_count(), 2U);
    EXPECT_EQ(model.cell(0, 0), "Album");
    page.activate_row(1);  // A file: nothing happens.
    EXPECT_EQ(page.folder(), "/Music");
    page.activate_row(0);
    EXPECT_EQ(page.folder(), "/Music/Album");
    EXPECT_EQ(model.cell(0, 1), "6.0 KB");
    page.go_up();
    page.go_up();
    EXPECT_EQ(page.folder(), "/");
}

/// Appends a little-endian value of n bytes.
void push_le(std::vector<u8>& out, u64 value, usize n) {
    for (usize i = 0; i < n; ++i) {
        out.push_back(static_cast<u8>(value >> (8 * i)));
    }
}

/// Makes a ZIP file whose files are stored (not compressed): a name and the contents of each file.
std::vector<u8> make_zip(const std::vector<std::pair<std::string, std::string>>& files) {
    std::vector<u8> out;
    std::vector<u8> central;
    for (const auto& [name, text] : files) {
        const std::vector<u8> data(text.begin(), text.end());
        const u32 crc = fs::crc32_of(data);
        const auto offset = out.size();
        for (auto* part : {&out, &central}) {
            const bool local = part == &out;
            push_le(*part, local ? 0x04034B50 : 0x02014B50, 4);
            if (!local) {
                push_le(*part, 20, 2);
            }
            push_le(*part, 20, 2);
            push_le(*part, 0, 6);  // flags, method (stored), time
            push_le(*part, 0x5D8E, 2);
            push_le(*part, crc, 4);
            push_le(*part, data.size(), 4);
            push_le(*part, data.size(), 4);
            push_le(*part, name.size(), 2);
            push_le(*part, 0, 2);
            if (!local) {
                push_le(*part, 0, 6);  // comment, disk, internal attributes
                push_le(*part, 0, 4);  // external attributes
                push_le(*part, offset, 4);
            }
            part->insert(part->end(), name.begin(), name.end());
        }
        out.insert(out.end(), data.begin(), data.end());
    }
    const auto central_at = out.size();
    out.insert(out.end(), central.begin(), central.end());
    push_le(out, 0x06054B50, 4);
    push_le(out, 0, 4);
    push_le(out, files.size(), 2);
    push_le(out, files.size(), 2);
    push_le(out, central.size(), 4);
    push_le(out, central_at, 4);
    push_le(out, 0, 2);
    return out;
}

/// Opens an archive on an ISO file from its row, shows its folders, and goes back to the folder of the ISO file.
TEST(ExploreFilesPage, OpensAnArchiveInAnImage) {
    Fixture f;
    ExploreFilesPage page(f.root, f.shell, f.posts.poster(), *f.source, f.settings);
    const auto zip = make_zip({{"Letters/hello.txt", "Hello from the archive"}, {"top.txt", "top"}});
    {
        fs::IsoBuilder builder;
        ASSERT_TRUE(builder.add_file("/Backups/docs.zip", zip.size(), {}, fs::bytes_reader(zip)).ok());
        fs::IsoBuildOptions options;
        options.header.label = "OUTER";
        auto sink = fs::FileSink::create(f.dir.path() / "outer.iso", 2048);
        ASSERT_TRUE(sink.ok());
        ASSERT_TRUE(builder.build(*sink.value(), options).ok());
    }
    f.open(page, f.dir.path() / "outer.iso");
    ASSERT_EQ(page.state(), ExploreFilesPage::State::ready) << page.notice_text();
    page.activate_row(0);
    ASSERT_EQ(page.folder(), "/Backups");
    ASSERT_EQ(page.file_model().row_count(), 1U);
    EXPECT_EQ(page.file_model().cell(0, 0), "docs.zip");
    page.activate_row(0);  // docs.zip
    page.wait_for_worker();
    f.posts.drain();
    ASSERT_EQ(page.state(), ExploreFilesPage::State::ready) << page.notice_text();
    ASSERT_EQ(page.depth(), 1U) << page.notice_text();
    ASSERT_TRUE(page.info().has_value());
    EXPECT_EQ(describe_browse(*page.info()), "ZIP archive · docs.zip");
    EXPECT_EQ(page.destination(), f.dir.path() / "outer" / "docs");
    const auto& model = page.file_model();
    ASSERT_EQ(model.row_count(), 2U);
    EXPECT_EQ(model.cell(0, 0), "Letters");
    EXPECT_EQ(model.cell(1, 0), "top.txt");
    page.activate_row(0);
    EXPECT_EQ(page.folder(), "/Letters");

    page.start_extract_all();
    f.finish(page);
    EXPECT_EQ(read_all(f.dir.path() / "outer" / "docs" / "Letters" / "hello.txt").size(), 22U);

    page.go_back();
    page.wait_for_worker();
    f.posts.drain();
    ASSERT_EQ(page.state(), ExploreFilesPage::State::ready) << page.notice_text();
    EXPECT_EQ(page.depth(), 0U);
    EXPECT_EQ(page.folder(), "/Backups");
    EXPECT_EQ(page.destination(), f.dir.path() / "outer");
    EXPECT_EQ(describe_browse(*page.info()), "ISO · session 1 of 1 · Joliet · OUTER");
}

/// Asks for the password of an encrypted DMG, refuses a wrong password, and opens the image with the right one.
TEST(ExploreFilesPage, UnlocksAnEncryptedDmg) {
    if (!fs::dmg_encryption_available()) {
        GTEST_SKIP() << "This build has no AES";
    }
    Fixture f;
    ExploreFilesPage page(f.root, f.shell, f.posts.poster(), *f.source, f.settings);
    make_iso(f.dir.path() / "disc.iso");
    ImageConvertSettings convert;
    convert.input = f.dir.path() / "disc.iso";
    convert.output = f.dir.path() / "secret.dmg";
    convert.format = ImageOutput::dmg;
    convert.output_password = "open sesame";
    auto written = ImageConvertJob(convert).run();
    ASSERT_TRUE(written.ok()) << written.error().message;
    ASSERT_TRUE(fs::image_needs_password(convert.output));

    f.open(page, convert.output);
    EXPECT_EQ(page.state(), ExploreFilesPage::State::empty);
    EXPECT_TRUE(page.asks_password());
    EXPECT_NE(page.notice_text().find("encrypted"), std::string::npos) << page.notice_text();

    page.unlock("wrong");
    f.finish(page);
    EXPECT_TRUE(page.asks_password());
    EXPECT_NE(page.notice_text().find("wrong"), std::string::npos) << page.notice_text();

    page.unlock("open sesame");
    f.finish(page);
    EXPECT_FALSE(page.asks_password());
    ASSERT_EQ(page.state(), ExploreFilesPage::State::ready) << page.notice_text();
    ASSERT_EQ(page.file_model().row_count(), 2U);
    EXPECT_EQ(page.file_model().cell(1, 0), "readme.txt");
}

/// Extracts the selected rows, then all files, and shows the result.
TEST(ExploreFilesPage, ExtractsSelectedAndAllFiles) {
    Fixture f;
    ExploreFilesPage page(f.root, f.shell, f.posts.poster(), *f.source, f.settings);
    make_iso(f.dir.path() / "disc.iso");
    f.open(page, f.dir.path() / "disc.iso");
    ASSERT_EQ(page.state(), ExploreFilesPage::State::ready);

    page.set_destination(f.dir.path() / "some");
    page.open_folder("/Music");
    page.select_rows({1});  // notes.txt
    page.start_extract_selected();
    EXPECT_EQ(page.state(), ExploreFilesPage::State::extracting);
    f.finish(page);
    ASSERT_EQ(page.state(), ExploreFilesPage::State::ready);
    ASSERT_TRUE(page.last_report().has_value()) << page.notice_text();
    EXPECT_EQ(page.last_report()->files, 1U);
    EXPECT_EQ(read_all(f.dir.path() / "some" / "notes.txt"), std::vector<u8>(5, 'n'));
    EXPECT_FALSE(std::filesystem::exists(f.dir.path() / "some" / "Album"));

    page.set_destination(f.dir.path() / "all");
    page.start_extract_all();
    f.finish(page);
    ASSERT_TRUE(page.last_report().has_value());
    EXPECT_EQ(page.last_report()->files, 3U);
    EXPECT_EQ(page.last_report()->bytes, 6008U);
    EXPECT_NE(page.notice_text().find("Extracted"), std::string::npos);
    EXPECT_EQ(read_all(f.dir.path() / "all" / "Music" / "Album" / "01 Intro.flac"), std::vector<u8>(6000, 'f'));
    EXPECT_EQ(read_all(f.dir.path() / "all" / "readme.txt"), std::vector<u8>(3, 'r'));
}

/// Writes an ISO file of two sessions: session 2 keeps keep.txt and drops gone.txt (4000 bytes of 'g').
void make_two_sessions(const std::filesystem::path& file) {
    fs::IsoBuilder first;
    ASSERT_TRUE(first.add_file("/KEEP.TXT", 10, {}, fs::bytes_reader(std::vector<u8>(10, 'k'))).ok());
    ASSERT_TRUE(first.add_file("/GONE.TXT", 4000, {}, fs::bytes_reader(std::vector<u8>(4000, 'g'))).ok());
    fs::MemorySink sink1(2048);
    auto r1 = first.build(sink1, {});
    ASSERT_TRUE(r1.ok());
    std::vector<u8> disc = sink1.take();
    fs::MemorySource source(disc, 2048);
    auto old = fs::open_iso9660(source);
    ASSERT_TRUE(old.ok());
    auto keep = old.value().find("/KEEP.TXT");
    ASSERT_TRUE(keep.ok());
    fs::IsoBuilder second;
    ASSERT_TRUE(second.add_existing_file("/KEEP.TXT", 10, {}, keep.value().extents).ok());
    fs::IsoBuildOptions o;
    o.session_start = r1.value().blocks + fs::kSessionGap;
    fs::MemorySink sink2(2048);
    ASSERT_TRUE(second.build(sink2, o).ok());
    disc.resize(static_cast<usize>(o.session_start) * 2048, 0);
    const std::vector<u8> s2 = sink2.take();
    disc.insert(disc.end(), s2.begin(), s2.end());
    std::ofstream out(file, std::ios::binary);
    out.write(reinterpret_cast<const char*>(disc.data()), static_cast<std::streamsize>(disc.size()));
}

/// Finds the file that a later session deleted, shows it in the table, extracts it, and shows the folders again.
TEST(ExploreFilesPage, FindsAndExtractsDeletedFiles) {
    Fixture f;
    ExploreFilesPage page(f.root, f.shell, f.posts.poster(), *f.source, f.settings);
    make_two_sessions(f.dir.path() / "multi.iso");
    f.open(page, f.dir.path() / "multi.iso");
    ASSERT_EQ(page.state(), ExploreFilesPage::State::ready);
    page.start_recover_scan(false);
    EXPECT_EQ(page.state(), ExploreFilesPage::State::scanning);
    f.finish(page);
    ASSERT_EQ(page.state(), ExploreFilesPage::State::ready);
    ASSERT_TRUE(page.recovering()) << page.notice_text();
    ASSERT_EQ(page.recovered().size(), 1U);
    EXPECT_EQ(page.recovered()[0].path, "/GONE.TXT");
    ASSERT_EQ(page.file_model().row_count(), 1U);
    EXPECT_EQ(page.file_model().cell(0, 3), "Session 1, deleted later · high");
    EXPECT_NE(page.notice_text().find("1 file can be recovered"), std::string::npos);

    page.set_destination(f.dir.path() / "out");
    page.start_extract_all();
    f.finish(page);
    ASSERT_TRUE(page.last_report().has_value()) << page.notice_text();
    EXPECT_EQ(page.last_report()->files, 1U);
    EXPECT_EQ(read_all(f.dir.path() / "out" / "Session 1" / "GONE.TXT"), std::vector<u8>(4000, 'g'));

    page.show_files();
    EXPECT_FALSE(page.recovering());
    EXPECT_EQ(page.folder(), "/");
}

/// Gives the row of a name in the folder on the screen, or the row count when the name is not there.
usize row_of(const ExploreFilesPage& page, const std::string& name) {
    const auto& entries = page.entries();
    for (usize i = 0; i < entries.size(); ++i) {
        if (entries[i].name == name) {
            return i;
        }
    }
    return entries.size();
}

/// Writes an ISO file with a WAV file (one second of a 440 Hz tone), a PNG picture (8 × 6), a text file with CR LF
/// line ends, an E4 bank (one preset and one sample) and bytes that are none of these.
void make_preview_iso(const std::filesystem::path& folder) {
    formats::PcmAudio tone;
    tone.sample_rate = 44100;
    tone.channels = 1;
    for (int i = 0; i < 44100; ++i) {
        tone.samples.push_back(0.5f * std::sin(2.0f * 3.14159265f * 440.0f * static_cast<f32>(i) / 44100.0f));
    }
    auto wav = formats::encode_wav(tone, formats::SampleFormat::int16);
    ASSERT_TRUE(wav.ok());
    std::vector<u8> wav_bytes(wav.value().size());
    std::memcpy(wav_bytes.data(), wav.value().data(), wav_bytes.size());
    ui::Image picture;
    picture.width = 8;
    picture.height = 6;
    picture.pixels.assign(48, ui::Color{200, 30, 60, 255});
    ASSERT_TRUE(ui::write_png(picture, folder / "pic.png").ok());
    const std::vector<u8> png = read_all(folder / "pic.png");
    const std::string text = "Hello\r\nWorld\r\n";
    const std::vector<u8> data{0x4D, 0x5A, 0x90, 0x00, 0x03, 0x00, 0x00, 0x00, 0x04};
    fs::IsoBuilder builder;
    ASSERT_TRUE(builder.add_file("/TONE.WAV", wav_bytes.size(), {}, fs::bytes_reader(wav_bytes)).ok());
    ASSERT_TRUE(builder.add_file("/PIC.PNG", png.size(), {}, fs::bytes_reader(png)).ok());
    ASSERT_TRUE(
        builder.add_file("/README.TXT", text.size(), {}, fs::bytes_reader(std::vector<u8>(text.begin(), text.end())))
            .ok());
    ASSERT_TRUE(builder.add_file("/DATA.BIN", data.size(), {}, fs::bytes_reader(data)).ok());
    const auto bank = formats::test::build_emu_bank(
        {"Strings"}, {{"Pad", std::vector<s16>(4410, 1000), std::vector<s16>(4410, -1000), 44100, false, 0, 0}});
    ASSERT_TRUE(builder.add_file("/BANK.E4B", bank.size(), {}, fs::bytes_reader(bank)).ok());
    auto sink = fs::FileSink::create(folder / "preview.iso", 2048);
    ASSERT_TRUE(sink.ok());
    ASSERT_TRUE(builder.build(*sink.value(), {}).ok());
}

/// Previews a picture, a text file, bytes, an audio file and an E4 bank, plays the audio and the first sample of the
/// bank on the null device, and closes the pane.
TEST(ExploreFilesPage, PreviewsFiles) {
    Fixture f;
    ExploreFilesPage page(f.root, f.shell, f.posts.poster(), *f.source, f.settings);
    page.set_audio_backend(audio::Backend::null);
    make_preview_iso(f.dir.path());
    f.open(page, f.dir.path() / "preview.iso");
    ASSERT_EQ(page.state(), ExploreFilesPage::State::ready);

    page.start_preview(row_of(page, "PIC.PNG"));
    EXPECT_EQ(page.state(), ExploreFilesPage::State::previewing);
    f.finish(page);
    ASSERT_TRUE(page.preview().has_value()) << page.notice_text();
    EXPECT_EQ(page.preview()->kind, PreviewKind::picture);
    EXPECT_TRUE(page.preview_shows_picture());

    page.start_preview(row_of(page, "README.TXT"));
    f.finish(page);
    ASSERT_TRUE(page.preview().has_value());
    EXPECT_EQ(page.preview()->kind, PreviewKind::text);
    EXPECT_EQ(page.preview_view_text(), "Hello\nWorld\n");
    EXPECT_FALSE(page.preview_shows_picture());

    page.start_preview(row_of(page, "DATA.BIN"));
    f.finish(page);
    ASSERT_TRUE(page.preview().has_value());
    EXPECT_EQ(page.preview()->kind, PreviewKind::bytes);
    EXPECT_EQ(page.preview_view_text().substr(0, 21), "00000000  4d 5a 90 00");

    page.start_preview(row_of(page, "TONE.WAV"));
    f.finish(page);
    ASSERT_TRUE(page.preview().has_value());
    EXPECT_EQ(page.preview()->kind, PreviewKind::audio);
    EXPECT_TRUE(page.preview_view_text().empty());
    page.play_preview();
    EXPECT_TRUE(page.preview_playing()) << page.notice_text();
    page.stop_preview();
    EXPECT_FALSE(page.preview_playing());

    page.start_preview(row_of(page, "BANK.E4B"));
    f.finish(page);
    ASSERT_TRUE(page.preview().has_value());
    EXPECT_EQ(page.preview()->kind, PreviewKind::bank);
    EXPECT_EQ(page.preview_view_text(), "Preset 000  Strings\nSample 001  Pad  · 44.1 kHz · stereo · 0.10 s\n");
    page.play_preview();
    EXPECT_TRUE(page.preview_playing()) << page.notice_text();
    page.stop_preview();

    page.close_preview();
    EXPECT_FALSE(page.preview().has_value());
}

/// Saves the samples of an E4 bank and of an Emulator X bank (with its SamplePool folder and one missing sample file)
/// of an ISO image as WAV files in the destination folder.
TEST(ExploreFilesPage, SavesBankSamplesAsWav) {
    Fixture f;
    ExploreFilesPage page(f.root, f.shell, f.posts.poster(), *f.source, f.settings);
    page.set_audio_backend(audio::Backend::null);
    const formats::test::TestSample kick{"Kick", std::vector<s16>(2000, 500), {}, 44100, false, 0, 0};
    const formats::test::TestSample pad{
        "Pad", std::vector<s16>(3000, 700), std::vector<s16>(3000, -700), 48000, true, 100, 2999};
    const auto e4 = formats::test::build_emu_bank({"Strings"}, {pad});
    const auto exb = formats::test::build_emux_bank({"Kit 1"}, {{1, "Kick"}, {2, "Pad"}, {3, "Gone"}});
    const auto ebl1 = formats::test::build_emux_sample(1, kick);
    const auto ebl2 = formats::test::build_emux_sample(2, pad);
    fs::IsoBuilder builder;
    ASSERT_TRUE(builder.add_file("/BANK.E4B", e4.size(), {}, fs::bytes_reader(e4)).ok());
    ASSERT_TRUE(builder.add_file("/Sets/Kit.exb", exb.size(), {}, fs::bytes_reader(exb)).ok());
    ASSERT_TRUE(builder.add_file("/Sets/SamplePool/KitSL001.ebl", ebl1.size(), {}, fs::bytes_reader(ebl1)).ok());
    ASSERT_TRUE(builder.add_file("/Sets/SamplePool/KitSL002.ebl", ebl2.size(), {}, fs::bytes_reader(ebl2)).ok());
    {
        auto sink = fs::FileSink::create(f.dir.path() / "banks.iso", 2048);
        ASSERT_TRUE(sink.ok());
        ASSERT_TRUE(builder.build(*sink.value(), {}).ok());
    }
    f.open(page, f.dir.path() / "banks.iso");
    ASSERT_EQ(page.state(), ExploreFilesPage::State::ready);
    const auto out = f.dir.path() / "wav";
    page.set_destination(out);

    page.start_preview(row_of(page, "BANK.E4B"));
    f.finish(page);
    ASSERT_TRUE(page.can_save_samples()) << page.notice_text();
    page.start_save_samples();
    f.finish(page);
    ASSERT_TRUE(page.last_samples().has_value()) << page.notice_text();
    EXPECT_EQ(page.last_samples()->written.size(), 1u);
    EXPECT_TRUE(std::filesystem::exists(out / "BANK" / "001 Pad.wav"));

    page.open_folder("/Sets");
    page.start_preview(row_of(page, "Kit.exb"));
    f.finish(page);
    ASSERT_TRUE(page.can_save_samples()) << page.notice_text();
    page.start_save_samples();
    f.finish(page);
    ASSERT_TRUE(page.last_samples().has_value());
    EXPECT_EQ(page.last_samples()->written.size(), 2u) << page.notice_text();
    EXPECT_EQ(page.last_samples()->missing.size(), 1u);
    EXPECT_TRUE(std::filesystem::exists(out / "Kit" / "001 Kick.wav"));
    EXPECT_TRUE(std::filesystem::exists(out / "Kit" / "002 Pad.wav"));

    page.start_preview(row_of(page, "Kit.exb"));
    f.finish(page);
    page.close_preview();
    EXPECT_FALSE(page.can_save_samples());
}

/// Writes the list of the files of the image as HTML, and refuses a file with another extension.
TEST(ExploreFilesPage, SavesAFileList) {
    Fixture f;
    ExploreFilesPage page(f.root, f.shell, f.posts.poster(), *f.source, f.settings);
    make_preview_iso(f.dir.path());
    f.open(page, f.dir.path() / "preview.iso");
    ASSERT_EQ(page.state(), ExploreFilesPage::State::ready);
    page.start_save_list(f.dir.path() / "list.html");
    EXPECT_EQ(page.state(), ExploreFilesPage::State::extracting);
    f.finish(page);
    ASSERT_TRUE(page.last_list_count().has_value()) << page.notice_text();
    EXPECT_EQ(*page.last_list_count(), 5u);
    std::ifstream in(f.dir.path() / "list.html");
    const std::string html((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    EXPECT_NE(html.find("<title>preview.iso</title>"), std::string::npos);
    EXPECT_NE(html.find("/README.TXT"), std::string::npos);
    page.start_save_list(f.dir.path() / "list.csv");
    f.finish(page);
    EXPECT_EQ(page.state(), ExploreFilesPage::State::ready);
    EXPECT_FALSE(std::filesystem::exists(f.dir.path() / "list.csv"));
}

/// A file that is not a disc image shows an error, and the page stays empty.
TEST(ExploreFilesPage, ShowsAnErrorForABadImage) {
    Fixture f;
    ExploreFilesPage page(f.root, f.shell, f.posts.poster(), *f.source, f.settings);
    {
        std::ofstream blank(f.dir.path() / "blank.iso", std::ios::binary);
        const std::vector<char> zeros(2048 * 40, 0);
        blank.write(zeros.data(), static_cast<std::streamsize>(zeros.size()));
    }
    f.open(page, f.dir.path() / "blank.iso");
    EXPECT_EQ(page.state(), ExploreFilesPage::State::empty);
    EXPECT_NE(page.notice_text().find("Dub cannot read the file system"), std::string::npos);
    EXPECT_EQ(page.file_model().row_count(), 0U);
}

/// Opens the disc in the demo drive: first blank, then with a data disc that the demo wrote.
TEST(ExploreFilesPage, OpensTheDiscInADrive) {
    Fixture f;
    f.settings.output_dir = f.dir.path() / "out";
    ExploreFilesPage page(f.root, f.shell, f.posts.poster(), *f.source, f.settings);
    EXPECT_EQ(page.selected_drive(), "Demo drive");
    page.open_disc(page.selected_drive());
    page.wait_for_worker();
    f.posts.drain();
    EXPECT_EQ(page.state(), ExploreFilesPage::State::empty);
    EXPECT_NE(page.notice_text().find("The disc has no data track"), std::string::npos) << page.notice_text();

    make_iso(f.dir.path() / "disc.iso");
    DataBurnSettings burn;
    auto burned = f.source->burn_data("Demo drive", f.dir.path() / "disc.iso", burn, {}, nullptr);
    ASSERT_TRUE(burned.ok()) << burned.error().message;
    page.open_disc("Demo drive");
    page.wait_for_worker();
    f.posts.drain();
    ASSERT_EQ(page.state(), ExploreFilesPage::State::ready) << page.notice_text();
    EXPECT_EQ(describe_browse(*page.info()), "Disc · session 1 of 1 · Joliet · EXPLORE");
    EXPECT_EQ(page.destination(), f.dir.path() / "out" / "EXPLORE");
    EXPECT_EQ(page.file_model().row_count(), 2U);
    page.start_extract_all();
    f.finish(page);
    ASSERT_TRUE(page.last_report().has_value());
    EXPECT_EQ(test::read_file(f.dir.path() / "out" / "EXPLORE" / "readme.txt").size(), 3U);
}

/// Lists the demo USB drives after the CD drive, and opens the files of the demo USB stick for reads only.
TEST(ExploreFilesPage, OpensAUsbDrive) {
    Fixture f;
    f.settings.output_dir = f.dir.path() / "out";
    ExploreFilesPage page(f.root, f.shell, f.posts.poster(), *f.source, f.settings);
    page.open_disc("demo-usb-1");
    page.wait_for_worker();
    f.posts.drain();
    ASSERT_EQ(page.state(), ExploreFilesPage::State::ready) << page.notice_text();
    EXPECT_EQ(describe_browse(*page.info()), "USB drive · partition 1 of 1 · FAT32 · DEMO STICK");
    ASSERT_EQ(page.info()->partitions.size(), 1U);
    EXPECT_EQ(page.info()->partition_scheme, "MBR");
    EXPECT_EQ(page.file_model().row_count(), 1U);
    page.start_extract_all();
    f.finish(page);
    ASSERT_TRUE(page.last_report().has_value());
    EXPECT_EQ(test::read_file(page.destination() / "README.TXT").size(), 45U);
}

/// Says that the demo memory card has no file system: it has no partition table and no volume.
TEST(ExploreFilesPage, SaysWhenAUsbDriveHasNoFileSystem) {
    Fixture f;
    ExploreFilesPage page(f.root, f.shell, f.posts.poster(), *f.source, f.settings);
    page.open_disc("demo-usb-2");
    page.wait_for_worker();
    f.posts.drain();
    EXPECT_EQ(page.state(), ExploreFilesPage::State::empty);
    EXPECT_NE(page.notice_text().find("Dub cannot read the file system of this drive"), std::string::npos)
        << page.notice_text();
}

/// Securely erases the file of the demo USB stick: the page writes over it, opens the drive again, and the file is
/// gone. The menu has the selection and the free space, each with the three secure modes.
TEST(ExploreFilesPage, SecurelyErasesAFileOfAUsbDrive) {
    Fixture f;
    ExploreFilesPage page(f.root, f.shell, f.posts.poster(), *f.source, f.settings);
    page.open_disc("demo-usb-1");
    f.finish(page);
    ASSERT_EQ(page.state(), ExploreFilesPage::State::ready) << page.notice_text();
    ASSERT_TRUE(page.can_secure_erase());
    auto items = page.secure_erase_menu_items();
    ASSERT_EQ(items.size(), 2U);
    EXPECT_FALSE(items[0].enabled);  // Nothing is selected.
    EXPECT_TRUE(items[1].enabled);
    EXPECT_EQ(items[1].submenu.size(), 3U);

    page.start_secure_erase(ExploreFilesPage::EraseTarget::selected, EraseMode::zeros);
    EXPECT_NE(page.notice_text().find("Nothing is selected"), std::string::npos);
    page.select_rows({0});
    EXPECT_TRUE(page.secure_erase_menu_items()[0].enabled);
    page.start_secure_erase(ExploreFilesPage::EraseTarget::selected, EraseMode::zeros);
    EXPECT_EQ(page.state(), ExploreFilesPage::State::erasing);
    f.finish(page);  // The erase, which then opens the drive again.
    f.finish(page);
    ASSERT_EQ(page.state(), ExploreFilesPage::State::ready) << page.notice_text();
    ASSERT_TRUE(page.last_erase().has_value());
    EXPECT_EQ(page.last_erase()->files, 1U);
    EXPECT_TRUE(page.last_erase()->removed);
    EXPECT_NE(page.notice_text().find("Securely erased"), std::string::npos) << page.notice_text();
    EXPECT_EQ(page.file_model().row_count(), 0U);
}

/// Changes the files of the demo USB stick: the Change menu adds a file and a folder, makes a folder, renames and
/// deletes. After each change the page opens the drive again in the same folder.
TEST(ExploreFilesPage, ChangesTheFilesOfAUsbDrive) {
    Fixture f;
    ExploreFilesPage page(f.root, f.shell, f.posts.poster(), *f.source, f.settings);
    page.open_disc("demo-usb-1");
    f.finish(page);
    ASSERT_EQ(page.state(), ExploreFilesPage::State::ready) << page.notice_text();
    ASSERT_TRUE(page.can_change_files());
    auto items = page.change_menu_items();
    ASSERT_EQ(items.size(), 5U);
    EXPECT_TRUE(items[0].enabled);
    EXPECT_FALSE(items[3].enabled);  // Rename needs one selected row.
    EXPECT_FALSE(items[4].enabled);  // Delete needs a selection.

    std::ofstream(f.dir.path() / "song.txt") << "la la la";
    std::filesystem::create_directories(f.dir.path() / "Album");
    std::ofstream(f.dir.path() / "Album" / "track.txt") << "one two";
    page.start_volume_change(volume_add({f.dir.path() / "song.txt", f.dir.path() / "Album"}, "/"), "Added");
    EXPECT_EQ(page.state(), ExploreFilesPage::State::changing);
    f.finish(page);  // The change, which then opens the drive again.
    f.finish(page);
    ASSERT_EQ(page.state(), ExploreFilesPage::State::ready) << page.notice_text();
    ASSERT_TRUE(page.last_change().has_value());
    EXPECT_EQ(page.last_change()->files, 2U);
    EXPECT_EQ(page.last_change()->folders, 1U);
    EXPECT_EQ(page.last_change()->file_system, "FAT32");
    EXPECT_NE(page.notice_text().find("Added"), std::string::npos) << page.notice_text();
    EXPECT_EQ(page.file_model().row_count(), 3U);

    page.open_folder("/Album");
    f.finish(page);
    VolumeChange folder;
    folder.kind = VolumeChangeKind::make_folder;
    folder.paths = {"/Album/Live"};
    page.start_volume_change(folder, "Folder made");
    f.finish(page);
    f.finish(page);
    ASSERT_EQ(page.state(), ExploreFilesPage::State::ready) << page.notice_text();
    EXPECT_EQ(page.folder(), "/Album");
    EXPECT_EQ(page.file_model().row_count(), 2U);

    page.select_rows({1});
    EXPECT_EQ(page.selected_paths(), std::vector<std::string>{"/Album/track.txt"});
    EXPECT_TRUE(page.change_menu_items()[3].enabled);
    VolumeChange rename;
    rename.kind = VolumeChangeKind::rename;
    rename.paths = page.selected_paths();
    rename.new_name = "Track One.txt";
    page.start_volume_change(rename, "Renamed");
    f.finish(page);
    f.finish(page);
    ASSERT_EQ(page.state(), ExploreFilesPage::State::ready) << page.notice_text();
    ASSERT_EQ(page.entries().size(), 2U);
    EXPECT_EQ(page.entries()[1].name, "Track One.txt");

    page.go_up();
    f.finish(page);
    VolumeChange remove;
    remove.kind = VolumeChangeKind::remove;
    remove.paths = {"/Album", "/song.txt"};
    page.start_volume_change(remove, "Deleted");
    f.finish(page);
    f.finish(page);
    ASSERT_EQ(page.state(), ExploreFilesPage::State::ready) << page.notice_text();
    EXPECT_EQ(page.last_change()->files, 2U);
    EXPECT_EQ(page.file_model().row_count(), 1U);
}

/// Runs the disk check (the demo source gives a clean result) before a change, then does the change.
TEST(ExploreFilesPage, ChecksTheVolumeBeforeAChange) {
    Fixture f;
    ExploreFilesPage page(f.root, f.shell, f.posts.poster(), *f.source, f.settings);
    page.open_disc("demo-usb-1");
    f.finish(page);
    ASSERT_EQ(page.state(), ExploreFilesPage::State::ready) << page.notice_text();
    VolumeChange folder;
    folder.kind = VolumeChangeKind::make_folder;
    folder.paths = {"/Checked"};
    page.start_volume_change(folder, "Folder made", true);
    EXPECT_EQ(page.state(), ExploreFilesPage::State::changing);
    f.finish(page);
    f.finish(page);
    ASSERT_EQ(page.state(), ExploreFilesPage::State::ready) << page.notice_text();
    EXPECT_NE(page.last_check_output().find("no problems"), std::string::npos) << page.last_check_output();
    ASSERT_TRUE(page.last_change().has_value());
    EXPECT_EQ(page.last_change()->folders, 1U);
    EXPECT_FALSE(page.check_offered());
}

/// Writes over the free space of a partition of a plain disk image: the file stays. A VHD cannot be erased in place.
TEST(ExploreFilesPage, WritesOverTheFreeSpaceOfADiskImage) {
    Fixture f;
    ExploreFilesPage page(f.root, f.shell, f.posts.poster(), *f.source, f.settings);
    make_disk(f.dir.path() / "disk.vhd");
    f.open(page, f.dir.path() / "disk.vhd");
    ASSERT_EQ(page.state(), ExploreFilesPage::State::ready) << page.notice_text();
    EXPECT_FALSE(page.can_secure_erase());

    make_disk(f.dir.path() / "disk.img", true);
    f.open(page, f.dir.path() / "disk.img");
    ASSERT_EQ(page.state(), ExploreFilesPage::State::ready) << page.notice_text();
    ASSERT_TRUE(page.can_secure_erase());
    page.open_partition(3);
    f.finish(page);
    ASSERT_EQ(page.info()->partition, 3);
    page.start_secure_erase(ExploreFilesPage::EraseTarget::free_space, EraseMode::random);
    f.finish(page);
    f.finish(page);
    ASSERT_EQ(page.state(), ExploreFilesPage::State::ready) << page.notice_text();
    EXPECT_EQ(page.info()->partition, 3);
    ASSERT_TRUE(page.last_erase().has_value());
    EXPECT_GT(page.last_erase()->overwritten, u64{30} << 20U);
    EXPECT_FALSE(page.last_erase()->removed);
    EXPECT_NE(page.notice_text().find("Free space written over"), std::string::npos) << page.notice_text();
    EXPECT_EQ(page.file_model().row_count(), 1U);
}

/// Forensic mode disables the changes and the secure erase of a USB drive, and a change does not start.
TEST(ExploreFilesPage, WritesNothingInForensicMode) {
    Fixture f;
    ExploreFilesPage page(f.root, f.shell, f.posts.poster(), *f.source, f.settings);
    ASSERT_TRUE(f.source->set_forensic_mode(true).ok());
    page.open_disc("demo-usb-1");
    f.finish(page);
    ASSERT_EQ(page.state(), ExploreFilesPage::State::ready) << page.notice_text();
    EXPECT_FALSE(page.can_change_files());
    EXPECT_FALSE(page.can_secure_erase());
    ASSERT_TRUE(f.source->set_forensic_mode(false).ok());
    page.refresh_write_actions();
    EXPECT_TRUE(page.can_change_files());
    ASSERT_TRUE(f.source->set_forensic_mode(true).ok());
    VolumeChange folder;
    folder.kind = VolumeChangeKind::make_folder;
    folder.paths = {"/Evidence"};
    page.start_volume_change(folder, "Folder made");
    EXPECT_EQ(page.state(), ExploreFilesPage::State::ready);
    EXPECT_FALSE(page.last_change().has_value());
}

/// Shows the console of a Wii disc, asks for the keys, refuses a file without a key and a wrong key, and shows the
/// files with the right key.
TEST(ExploreFilesPage, OpensAWiiDiscWithAKeyFile) {
    if (!fs::disc_decryption_available()) {
        GTEST_SKIP() << "This build has no OpenSSL";
    }
    Fixture f;
    ExploreFilesPage page(f.root, f.shell, f.posts.poster(), *f.source, f.settings);
    const auto key = fs::test::test_key(0x31);
    /// Writes bytes to a file of the test folder.
    const auto write = [&f](const char* name, std::span<const u8> bytes) {
        std::ofstream(f.dir.path() / name, std::ios::binary)
            .write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
        return f.dir.path() / name;
    };
    const auto image = write("wii.iso", fs::test::make_wii_disc({{"a/b.bin", fs::test::pattern(3000, 5)}}, key, key));
    f.open(page, image);
    ASSERT_EQ(page.state(), ExploreFilesPage::State::ready) << page.notice_text();
    EXPECT_NE(describe_browse(*page.info()).find(" · Wii"), std::string::npos) << describe_browse(*page.info());
    EXPECT_TRUE(page.asks_keys());
    EXPECT_NE(page.notice_text().find("encrypted"), std::string::npos) << page.notice_text();
    EXPECT_EQ(page.file_model().row_count(), 0U);

    page.use_key_file(write("bad.txt", std::vector<u8>{'n', 'o'}));
    EXPECT_NE(page.notice_text().find("could not be read"), std::string::npos) << page.notice_text();
    page.use_key_file(write("wrong.key", fs::test::test_key(1)));
    f.finish(page);
    EXPECT_TRUE(page.asks_keys());
    EXPECT_NE(page.notice_text().find("do not open"), std::string::npos) << page.notice_text();

    page.use_key_file(write("right.key", key));
    f.finish(page);
    ASSERT_EQ(page.state(), ExploreFilesPage::State::ready) << page.notice_text();
    EXPECT_FALSE(page.asks_keys());
    EXPECT_GT(page.file_model().row_count(), 0U);
}

}  // namespace
}  // namespace dc::dub::app
